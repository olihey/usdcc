// One attribute's animation pasted onto any other (docs/done/VALUE_CLIPBOARD.md §7.3):
// anim::copyAnimation() and anim::pasteAnimation() with its four ways, keys converted to
// another type, a curve that stays one or becomes samples, and prim_actions::pasteAnimation(),
// which is one undo step and widens the stage's range.
#include "test_harness.h"

#include "usdcc/usd/anim_edit.h"
#include "usdcc/usd/prim_actions.h"
#include "usdcc/usd/stage_manager.h"
#include "usdcc/usd/time_range.h"
#include "usdcc/usd/undo_manager.h"

#include <pxr/base/gf/vec3f.h>
#include <pxr/base/ts/knot.h>
#include <pxr/base/ts/spline.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/cube.h>
#include <pxr/usd/usdGeom/sphere.h>

#include <QUndoStack>

#include <cmath>
#include <string>
#include <vector>

using namespace PXR_NS;
namespace anim = usdcc::usd::anim;
namespace prim_actions = usdcc::usd::prim_actions;
using usdcc::usd::StageManager;
using usdcc::usd::StageRefPtr;
using usdcc::usd::UndoManager;

namespace {
bool isClose(double a, double b) { return std::abs(a - b) < 1e-6; }

template <class T>
T at(const UsdAttribute& attribute, double time) {
    T value{};
    attribute.Get(&value, time);
    return value;
}

std::vector<double> timesOf(const UsdAttribute& attribute) { return anim::keyTimes({attribute}); }

// A cube whose size has keys at 0, 10 and 20: 1, 3 and 2.
UsdAttribute keyedSize(const UsdStageRefPtr& stage, const char* path = "/Cube") {
    const UsdAttribute size = UsdGeomCube::Define(stage, SdfPath(path)).GetSizeAttr();
    size.Set(1.0, 0.0);
    size.Set(3.0, 10.0);
    size.Set(2.0, 20.0);
    return size;
}

// A custom attribute of `type` on a prim of its own.
UsdAttribute attributeOf(const UsdStageRefPtr& stage, const char* path, const SdfValueTypeName& type) {
    return stage->DefinePrim(SdfPath(path), TfToken("Scope")).CreateAttribute(TfToken("value"), type);
}

// The pre and post tangents of the knot at `time`, as text, to compare two curves' with.
std::string tangentsAt(const UsdAttribute& attribute, double time) {
    TsKnot knot;
    if (!attribute.GetSpline().GetKnot(time, &knot)) return "no knot";
    VtValue pre, post;
    knot.GetPreTanSlope(&pre);
    knot.GetPostTanSlope(&post);
    const VtValue preCast = VtValue::Cast<double>(pre);
    const VtValue postCast = VtValue::Cast<double>(post);
    return TfStringPrintf("%.4f/%.4f %.4f/%.4f", knot.GetPreTanWidth(), preCast.IsHolding<double>() ? preCast.UncheckedGet<double>() : 0.0,
                          knot.GetPostTanWidth(), postCast.IsHolding<double>() ? postCast.UncheckedGet<double>() : 0.0);
}
}  // namespace

// Samples onto the same type and onto others, every key converted.
USDCC_TEST(anim_paste_samples) {
    const UsdStageRefPtr stage = UsdStage::CreateInMemory();
    const UsdAttribute size = keyedSize(stage);
    const anim::CopiedAnimation copied = anim::copyAnimation(size);
    CHECK(!copied.empty() && copied.samples.size() == 3 && copied.spline.IsEmpty() && copied.type == SdfValueTypeNames->Double,
          "three samples copied");
    CHECK(copied.times() == std::vector<double>({0.0, 10.0, 20.0}) && copied.firstValue() == VtValue(1.0), "its times and first value");
    CHECK(anim::copyAnimation(UsdGeomSphere::Define(stage, SdfPath("/Still")).GetRadiusAttr()).empty(), "nothing from one not animated");

    // The same type.
    const UsdAttribute radius = UsdGeomSphere::Define(stage, SdfPath("/Ball")).GetRadiusAttr();
    std::optional<anim::PastedAnimation> pasted = anim::pasteAnimation(copied, radius, anim::PasteWay::Replace, 0.0);
    CHECK(pasted && pasted->keys == 3 && isClose(pasted->first, 0.0) && isClose(pasted->last, 20.0) && !pasted->curve, "three keys pasted");
    CHECK(timesOf(radius) == std::vector<double>({0.0, 10.0, 20.0}) && isClose(at<double>(radius, 10.0), 3.0), "the same keys");

    // Another type: each key converted.
    const UsdAttribute asFloat = attributeOf(stage, "/Float", SdfValueTypeNames->Float);
    CHECK(anim::pasteAnimation(copied, asFloat, anim::PasteWay::Replace, 0.0).has_value(), "onto a float");
    CHECK(timesOf(asFloat) == std::vector<double>({0.0, 10.0, 20.0}) && isClose(at<float>(asFloat, 20.0), 2.0), "as floats");
    const UsdAttribute asVector = attributeOf(stage, "/Vector", SdfValueTypeNames->Float3);
    CHECK(anim::pasteAnimation(copied, asVector, anim::PasteWay::Replace, 0.0).has_value(), "onto a float3");
    CHECK(at<GfVec3f>(asVector, 10.0) == GfVec3f(3.0f), "a number onto each component");
    const UsdAttribute asText = attributeOf(stage, "/Text", SdfValueTypeNames->String);
    CHECK(anim::pasteAnimation(copied, asText, anim::PasteWay::Replace, 0.0).has_value() && at<std::string>(asText, 10.0) == "3",
          "onto a string: '%s'", at<std::string>(asText, 10.0).c_str());

    // A choice is made once and counts for every key.
    asVector.Set(GfVec3f(1, 2, 3), 0.0);
    asVector.Set(GfVec3f(4, 5, 6), 5.0);
    const anim::CopiedAnimation vectors = anim::copyAnimation(asVector);
    const std::vector<usdcc::usd::Conversion> ways =
        usdcc::usd::conversions(vectors.firstValue(), vectors.type, SdfValueTypeNames->Double);
    std::size_t y = ways.size();
    for (std::size_t i = 0; i < ways.size(); ++i) {
        if (ways[i].label == "Y") y = i;
    }
    CHECK(y < ways.size(), "a vector onto a number has Y among its ways");
    const UsdAttribute asDouble = attributeOf(stage, "/Double", SdfValueTypeNames->Double);
    CHECK(anim::pasteAnimation(vectors, asDouble, anim::PasteWay::Replace, 0.0, y).has_value(), "pasted that way");
    CHECK(isClose(at<double>(asDouble, 0.0), 2.0) && isClose(at<double>(asDouble, 5.0), 5.0), "Y of every key: %g, %g",
          at<double>(asDouble, 0.0), at<double>(asDouble, 5.0));

    // What doesn't convert is refused, with the reason.
    const UsdAttribute asBool = attributeOf(stage, "/Bool", SdfValueTypeNames->Bool);
    std::string why;
    CHECK(!anim::pasteAnimation(anim::copyAnimation(asText), asBool, anim::PasteWay::Replace, 0.0, 0, {}, &why) && !why.empty(),
          "\"3\" is no bool: '%s'", why.c_str());
    CHECK(!anim::pasteAnimation({}, asBool, anim::PasteWay::Replace, 0.0, 0, {}, &why), "nothing to paste");
}

// The four ways (decision 7).
USDCC_TEST(anim_paste_ways) {
    const UsdStageRefPtr stage = UsdStage::CreateInMemory();
    anim::CopiedAnimation copied;
    copied.type = SdfValueTypeNames->Double;
    copied.samples = {{10.0, VtValue(7.0)}, {14.0, VtValue(8.0)}};
    const auto target = [&stage](const char* path) { return keyedSize(stage, path); };  // keys at 0, 10, 20

    const UsdAttribute replaced = target("/Replace");
    CHECK(anim::pasteAnimation(copied, replaced, anim::PasteWay::Replace, 3.0).has_value(), "Replace");
    CHECK(timesOf(replaced) == std::vector<double>({10.0, 14.0}) && isClose(at<double>(replaced, 10.0), 7.0), "only the copied keys");

    const UsdAttribute replacedFrom = target("/ReplaceFrom");
    const std::optional<anim::PastedAnimation> from = anim::pasteAnimation(copied, replacedFrom, anim::PasteWay::ReplaceFromCurrentFrame, 3.0);
    CHECK(from && isClose(from->first, 3.0) && isClose(from->last, 7.0), "Replace from Current Frame");
    CHECK(timesOf(replacedFrom) == std::vector<double>({3.0, 7.0}) && isClose(at<double>(replacedFrom, 7.0), 8.0),
          "the earliest at the frame, the spacing kept");

    const UsdAttribute merged = target("/Merge");
    CHECK(anim::pasteAnimation(copied, merged, anim::PasteWay::Merge, 3.0).has_value(), "Merge");
    CHECK(timesOf(merged) == std::vector<double>({0.0, 10.0, 14.0, 20.0}), "the keys that were there stay");
    CHECK(isClose(at<double>(merged, 10.0), 7.0) && isClose(at<double>(merged, 0.0), 1.0) && isClose(at<double>(merged, 20.0), 2.0),
          "but for the one at a copied key's time");

    const UsdAttribute mergedFrom = target("/MergeFrom");
    CHECK(anim::pasteAnimation(copied, mergedFrom, anim::PasteWay::MergeFromCurrentFrame, 16.0).has_value(), "Merge from Current Frame");
    CHECK(timesOf(mergedFrom) == std::vector<double>({0.0, 10.0, 16.0, 20.0}) && isClose(at<double>(mergedFrom, 16.0), 7.0) &&
              isClose(at<double>(mergedFrom, 20.0), 8.0),
          "from the frame, over the key it lands on");

    // An attribute that wasn't animated keeps its default and gets the keys.
    const UsdAttribute still = UsdGeomSphere::Define(stage, SdfPath("/Still")).GetRadiusAttr();
    still.Set(5.0);
    CHECK(anim::pasteAnimation(copied, still, anim::PasteWay::Merge, 0.0).has_value(), "Merge onto one not animated");
    double fallback = 0.0;
    CHECK(still.Get(&fallback, UsdTimeCode::Default()) && isClose(fallback, 5.0) && timesOf(still) == std::vector<double>({10.0, 14.0}),
          "its default stays");

    // Replace takes the edit target's animation away, not a weaker layer's.
    const SdfLayerRefPtr weak = SdfLayer::CreateAnonymous("weak.usda");
    const UsdStageRefPtr layered = UsdStage::CreateInMemory();
    layered->GetRootLayer()->GetSubLayerPaths().push_back(weak->GetIdentifier());
    layered->SetEditTarget(UsdEditTarget(weak));
    const UsdAttribute below = keyedSize(layered);
    layered->SetEditTarget(UsdEditTarget(layered->GetRootLayer()));
    CHECK(anim::pasteAnimation(copied, below, anim::PasteWay::Replace, 0.0).has_value(), "Replace over a weaker layer's");
    CHECK(layered->GetRootLayer()->ListTimeSamplesForPath(below.GetPath()).size() == 2 &&
              weak->ListTimeSamplesForPath(below.GetPath()).size() == 3,
          "the weaker layer keeps its own");
}

// A curve stays a curve where the attribute can have one, and is samples anywhere else.
USDCC_TEST(anim_paste_curves) {
    const UsdStageRefPtr stage = UsdStage::CreateInMemory();
    const UsdAttribute size = keyedSize(stage);
    CHECK(anim::convertToCurve(size) && anim::hasCurve(size), "a curve to copy");
    const anim::CopiedAnimation copied = anim::copyAnimation(size);
    CHECK(!copied.spline.IsEmpty() && copied.samples.empty() && copied.times() == std::vector<double>({0.0, 10.0, 20.0}),
          "its spline is what is copied");
    const std::string tangents = tangentsAt(size, 10.0);
    const double between = at<double>(size, 5.0);

    // Onto a double: the same curve.
    const UsdAttribute radius = UsdGeomSphere::Define(stage, SdfPath("/Ball")).GetRadiusAttr();
    std::optional<anim::PastedAnimation> pasted = anim::pasteAnimation(copied, radius, anim::PasteWay::Replace, 0.0);
    CHECK(pasted && pasted->curve && pasted->keys == 3, "pasted as a curve");
    CHECK(anim::hasCurve(radius) && radius.GetNumTimeSamples() == 0 && isClose(at<double>(radius, 5.0), between), "the same curve: %g, %g",
          at<double>(radius, 5.0), between);
    CHECK(tangentsAt(radius, 10.0) == tangents, "with its tangents: %s, %s", tangentsAt(radius, 10.0).c_str(), tangents.c_str());

    // From the current frame: the knots moved, the shape kept.
    const UsdAttribute moved = UsdGeomSphere::Define(stage, SdfPath("/Moved")).GetRadiusAttr();
    pasted = anim::pasteAnimation(copied, moved, anim::PasteWay::ReplaceFromCurrentFrame, 100.0);
    CHECK(pasted && isClose(pasted->first, 100.0) && isClose(pasted->last, 120.0) && timesOf(moved) == std::vector<double>({100.0, 110.0, 120.0}),
          "moved in time");
    CHECK(isClose(at<double>(moved, 105.0), between) && tangentsAt(moved, 110.0) == tangents, "the same shape");

    // Onto a float: still a curve, its values and tangents cast.
    const UsdAttribute asFloat = attributeOf(stage, "/Float", SdfValueTypeNames->Float);
    pasted = anim::pasteAnimation(copied, asFloat, anim::PasteWay::Replace, 0.0);
    CHECK(pasted && pasted->curve && anim::hasCurve(asFloat) && asFloat.GetSpline().GetValueType() == TfType::Find<float>(),
          "a curve of floats");
    CHECK(std::abs(at<float>(asFloat, 5.0) - between) < 1e-4 && tangentsAt(asFloat, 10.0) == tangents, "the same shape: %g, %s",
          double(at<float>(asFloat, 5.0)), tangentsAt(asFloat, 10.0).c_str());

    // Onto a float3: samples, one a frame and at each knot.
    const UsdAttribute asVector = attributeOf(stage, "/Vector", SdfValueTypeNames->Float3);
    pasted = anim::pasteAnimation(copied, asVector, anim::PasteWay::Replace, 0.0);
    CHECK(pasted && !pasted->curve && !anim::hasCurve(asVector) && asVector.GetNumTimeSamples() == 21, "baked: %zu samples",
          asVector.GetNumTimeSamples());
    CHECK(std::abs(at<GfVec3f>(asVector, 5.0)[1] - between) < 1e-4, "with the curve's values");

    // Merged into a curve: its knots among the target's, tangents kept.
    const UsdAttribute other = UsdGeomCube::Define(stage, SdfPath("/Other")).GetSizeAttr();
    other.Set(0.0, -10.0);
    other.Set(9.0, 30.0);
    CHECK(anim::convertToCurve(other), "a curve to merge into");
    pasted = anim::pasteAnimation(copied, other, anim::PasteWay::Merge, 0.0);
    CHECK(pasted && pasted->curve && anim::hasCurve(other) && timesOf(other) == std::vector<double>({-10.0, 0.0, 10.0, 20.0, 30.0}),
          "five knots");
    CHECK(tangentsAt(other, 10.0) == tangents && isClose(at<double>(other, 10.0), 3.0), "the pasted ones as they were: %s",
          tangentsAt(other, 10.0).c_str());

    // Merged into samples: as samples.
    const UsdAttribute sampled = keyedSize(stage, "/Sampled");
    sampled.Set(4.0, 40.0);
    pasted = anim::pasteAnimation(copied, sampled, anim::PasteWay::Merge, 0.0);
    CHECK(pasted && !pasted->curve && !anim::hasCurve(sampled) && sampled.GetNumTimeSamples() == 22, "samples stay samples: %zu",
          sampled.GetNumTimeSamples());
}

// One undo step, and a stage's range that grows with it (decision 9).
USDCC_TEST(anim_paste_undo_and_range) {
    StageManager manager;
    UndoManager undo;
    const StageRefPtr stage = manager.createStage();
    const UsdStageRefPtr usd = stage->usdStage();
    usd->SetStartTimeCode(0.0);
    usd->SetEndTimeCode(24.0);
    const UsdAttribute size = keyedSize(usd);
    const UsdAttribute radius = UsdGeomSphere::Define(usd, SdfPath("/Ball")).GetRadiusAttr();
    const anim::CopiedAnimation copied = anim::copyAnimation(size);
    QUndoStack* stack = undo.stack(stage);
    const int before = stack->count();

    // Inside the range: nothing but the keys.
    std::optional<anim::PastedAnimation> pasted = prim_actions::pasteAnimation(undo, stage, radius.GetPath(), copied, anim::PasteWay::Replace);
    CHECK(pasted && stack->count() == before + 1 && stack->undoText() == "Replace Animation of radius", "one step: [%s]",
          qPrintable(stack->undoText()));
    CHECK(isClose(usd->GetEndTimeCode(), 24.0) && timesOf(radius) == std::vector<double>({0.0, 10.0, 20.0}), "the range as it was");
    stack->undo();
    CHECK(timesOf(radius).empty(), "undone");

    // From a frame near the end: the range grows, in the same step.
    stage->setTime(18.0);
    pasted = prim_actions::pasteAnimation(undo, stage, radius.GetPath(), copied, anim::PasteWay::MergeFromCurrentFrame);
    CHECK(pasted && isClose(pasted->last, 38.0) && stack->count() == before + 1 && stack->undoText() == "Merge Animation into radius",
          "one step: [%s]", qPrintable(stack->undoText()));
    CHECK(isClose(usd->GetStartTimeCode(), 0.0) && isClose(usd->GetEndTimeCode(), 38.0), "the stage ends later: %g", usd->GetEndTimeCode());
    stack->undo();
    CHECK(timesOf(radius).empty() && isClose(usd->GetEndTimeCode(), 24.0), "undo puts it back: %g", usd->GetEndTimeCode());
    stack->redo();
    CHECK(timesOf(radius) == std::vector<double>({18.0, 28.0, 38.0}) && isClose(usd->GetEndTimeCode(), 38.0), "and redo");

    // Before the start too.
    stage->setTime(-5.0);
    pasted = prim_actions::pasteAnimation(undo, stage, radius.GetPath(), copied, anim::PasteWay::ReplaceFromCurrentFrame);
    CHECK(pasted && isClose(usd->GetStartTimeCode(), -5.0), "the stage starts earlier: %g", usd->GetStartTimeCode());

    // Refused: no step, nothing changed.
    const UsdAttribute asBool = attributeOf(usd, "/Bool", SdfValueTypeNames->Bool);
    anim::CopiedAnimation text;
    text.type = SdfValueTypeNames->String;
    text.samples = {{0.0, VtValue(std::string("yes"))}, {1.0, VtValue(std::string("perhaps"))}};
    const int count = stack->count();
    QString why;
    CHECK(!prim_actions::pasteAnimation(undo, stage, asBool.GetPath(), text, anim::PasteWay::Replace, 0, {}, &why) && !why.isEmpty(),
          "a key that doesn't convert: [%s]", qPrintable(why));
    CHECK(stack->count() == count && asBool.GetNumTimeSamples() == 0, "leaves nothing behind");

    // A stage without an authored range: the range the app plays grows, and no layer is told.
    const StageRefPtr bare = manager.createStage();
    const UsdAttribute bareRadius = UsdGeomSphere::Define(bare->usdStage(), SdfPath("/Ball")).GetRadiusAttr();
    CHECK(!usdcc::usd::hasAuthoredTimeRange(bare->usdStage()), "no range authored");
    bare->setTime(95.0);
    pasted = prim_actions::pasteAnimation(undo, bare, bareRadius.GetPath(), copied, anim::PasteWay::ReplaceFromCurrentFrame);
    CHECK(pasted && isClose(pasted->last, 115.0), "pasted past 100");
    CHECK(isClose(bare->playbackRange().end, 115.0) && isClose(bare->playbackRange().start, 0.0) &&
              !usdcc::usd::hasAuthoredTimeRange(bare->usdStage()),
          "the playback range holds it: %g", bare->playbackRange().end);

    // Another frame rate: the time codes are the same.
    const StageRefPtr fast = manager.createStage();
    fast->usdStage()->SetTimeCodesPerSecond(60.0);
    const UsdAttribute fastRadius = UsdGeomSphere::Define(fast->usdStage(), SdfPath("/Ball")).GetRadiusAttr();
    CHECK(prim_actions::pasteAnimation(undo, fast, fastRadius.GetPath(), copied, anim::PasteWay::Replace).has_value() &&
              timesOf(fastRadius) == std::vector<double>({0.0, 10.0, 20.0}),
          "24 into 60: the keys at the same time codes");
}
