// Outlines drawn as an inverted hull (docs/done/OUTLINE_HULLS.md): which shapes are found and which
// only look like one, and what taking them out leaves of a mesh, its primvars and its subsets.
// Runs in usdcc_tests.
#include "test_harness.h"

#include "usdcc/usd/outline_hulls.h"

#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/vt/array.h>
#include <pxr/usd/sdf/copyUtils.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/schema.h>
#include <pxr/usd/usd/editTarget.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/primvarsAPI.h>
#include <pxr/usd/usdGeom/subset.h>
#include <pxr/usd/usdGeom/tokens.h>
#include <pxr/usd/usdGeom/xform.h>
#include <pxr/usd/usdGeom/xformCommonAPI.h>
#include <pxr/usd/usdShade/material.h>
#include <pxr/usd/usdShade/materialBindingAPI.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace usdcc::usd;

namespace {

struct Shape {
    std::vector<GfVec3f> points;
    std::vector<std::vector<int>> faces;
};

// The same faces, turned to look the other way.
Shape turned(Shape shape) {
    for (std::vector<int>& face : shape.faces) std::reverse(face.begin(), face.end());
    return shape;
}

Shape joined(const std::vector<Shape>& shapes) {
    Shape all;
    for (const Shape& shape : shapes) {
        const int first = int(all.points.size());
        all.points.insert(all.points.end(), shape.points.begin(), shape.points.end());
        for (std::vector<int> face : shape.faces) {
            for (int& index : face) index += first;
            all.faces.push_back(std::move(face));
        }
    }
    return all;
}

// A ring around Y, 2 across from middle to middle and `tube` thick, a little bumpy with `bumps`.
Shape ring(double tube, int around = 48, int across = 24, double bumps = 0.0) {
    Shape shape;
    for (int i = 0; i < around; ++i) {
        for (int j = 0; j < across; ++j) {
            const double a = 2.0 * std::numbers::pi * i / around;
            const double b = 2.0 * std::numbers::pi * j / across;
            const double r = tube + bumps * std::sin(5.0 * a) * std::cos(3.0 * b);
            const double out = 1.0 + r * std::cos(b);
            shape.points.emplace_back(GfVec3d(out * std::cos(a), r * std::sin(b), -out * std::sin(a)));
            const int nextI = (i + 1) % around;
            const int nextJ = (j + 1) % across;
            shape.faces.push_back({i * across + j, nextI * across + j, nextI * across + nextJ, i * across + nextJ});
        }
    }
    return shape;
}

// The upper half of a ball, open below.
Shape dome(double radius) {
    constexpr int kAround = 32;
    constexpr int kDown = 12;
    Shape shape;
    for (int i = 0; i < kAround; ++i) {
        for (int j = 0; j <= kDown; ++j) {
            const double a = 2.0 * std::numbers::pi * i / kAround;
            const double b = (0.05 + 0.45 * j / kDown) * std::numbers::pi;
            shape.points.emplace_back(GfVec3d(std::sin(b) * std::cos(a), std::cos(b), -std::sin(b) * std::sin(a)) * radius);
        }
    }
    for (int i = 0; i < kAround; ++i) {
        const int next = (i + 1) % kAround;
        for (int j = 0; j < kDown; ++j) {
            shape.faces.push_back({i * (kDown + 1) + j, i * (kDown + 1) + j + 1, next * (kDown + 1) + j + 1, next * (kDown + 1) + j});
        }
    }
    return shape;
}

// Every face with points of its own, as a file with flat normals has them.
Shape split(const Shape& shape) {
    Shape out;
    for (const std::vector<int>& face : shape.faces) {
        std::vector<int> own;
        for (const int index : face) {
            own.push_back(int(out.points.size()));
            out.points.push_back(shape.points[std::size_t(index)]);
        }
        out.faces.push_back(std::move(own));
    }
    return out;
}

UsdGeomMesh put(const UsdStageRefPtr& stage, const std::string& path, const Shape& shape) {
    const UsdGeomMesh mesh = UsdGeomMesh::Define(stage, SdfPath(path));
    VtIntArray counts;
    VtIntArray indices;
    for (const std::vector<int>& face : shape.faces) {
        counts.push_back(int(face.size()));
        for (const int index : face) indices.push_back(index);
    }
    mesh.CreatePointsAttr().Set(VtVec3fArray(shape.points.begin(), shape.points.end()));
    mesh.CreateFaceVertexCountsAttr().Set(counts);
    mesh.CreateFaceVertexIndicesAttr().Set(indices);
    return mesh;
}

VtIntArray numbers(int first, int last) {
    VtIntArray out;
    for (int i = first; i < last; ++i) out.push_back(i);
    return out;
}

UsdGeomSubset bind(const UsdGeomMesh& mesh, const std::string& name, int first, int last) {
    const UsdStagePtr stage = mesh.GetPrim().GetStage();
    const UsdShadeMaterial material = UsdShadeMaterial::Define(stage, SdfPath("/Looks/" + name));
    const UsdGeomSubset subset = UsdShadeMaterialBindingAPI::Apply(mesh.GetPrim()).CreateMaterialBindSubset(TfToken(name), numbers(first, last));
    UsdShadeMaterialBindingAPI::Apply(subset.GetPrim()).Bind(material);
    return subset;
}

// "/Hull all, /Body 1152" for what findOutlineHulls() finds.
std::string found(const UsdStageRefPtr& stage) {
    std::string text;
    for (const OutlineHull& hull : findOutlineHulls(stage)) {
        if (!text.empty()) text += ", ";
        text += hull.mesh.GetString() + (hull.whole ? " all" : " " + std::to_string(hull.faces.size()));
    }
    return text;
}

std::string foundIn(const std::function<void(const UsdStageRefPtr&)>& fill) {
    const UsdStageRefPtr stage = UsdStage::CreateInMemory();
    fill(stage);
    return found(stage);
}

template <typename T>
T valueOf(const UsdAttribute& attribute, const UsdTimeCode& time = UsdTimeCode::Default()) {
    T value{};
    attribute.Get(&value, time);
    return value;
}

// A ring of 8 by 4 faces and its outline in one mesh, the outline's 32 faces last.
constexpr int kFaces = 32;
Shape smallPair() { return joined({ring(0.35, 8, 4), turned(ring(0.37, 8, 4))}); }

}  // namespace

USDCC_TEST(outline_hulls_found) {
    const Shape body = ring(0.35);
    const Shape hull = turned(ring(0.37));
    std::string text = foundIn([&](const UsdStageRefPtr& stage) {
        put(stage, "/Body", body);
        put(stage, "/Hull", hull);
    });
    CHECK(text == "/Hull all", "a mesh of its own: %s", text.c_str());

    text = foundIn([&](const UsdStageRefPtr& stage) { put(stage, "/Body", joined({body, hull})); });
    CHECK(text == "/Body 1152", "in the model's mesh, with its material: %s", text.c_str());

    text = foundIn([&](const UsdStageRefPtr& stage) {
        const UsdGeomMesh mesh = put(stage, "/Body", joined({body, hull}));
        bind(mesh, "Skin", 0, 1152);
        bind(mesh, "Line", 1152, 2304);
    });
    CHECK(text == "/Body 1152", "in the model's mesh, with its own material: %s", text.c_str());

    text = foundIn([&](const UsdStageRefPtr& stage) {
        put(stage, "/Body", split(body));
        put(stage, "/Hull", split(hull));
    });
    CHECK(text == "/Hull all", "with every face's points its own: %s", text.c_str());

    text = foundIn([&](const UsdStageRefPtr& stage) {
        const UsdGeomXform mirror = UsdGeomXform::Define(stage, SdfPath("/Mirror"));
        UsdGeomXformCommonAPI(mirror).SetScale(GfVec3f(-100, 100, 100));
        put(stage, "/Mirror/Body", body);
        put(stage, "/Mirror/Hull", hull);
    });
    CHECK(text == "/Mirror/Hull all", "mirrored and scaled: %s", text.c_str());

    text = foundIn([&](const UsdStageRefPtr& stage) {
        put(stage, "/Body", turned(body)).CreateOrientationAttr(VtValue(UsdGeomTokens->leftHanded));
        put(stage, "/Hull", turned(hull)).CreateOrientationAttr(VtValue(UsdGeomTokens->leftHanded));
    });
    CHECK(text == "/Hull all", "left-handed: %s", text.c_str());

    text = foundIn([&](const UsdStageRefPtr& stage) {
        put(stage, "/Body", ring(0.35, 48, 24, 0.02));
        put(stage, "/Hull", turned(ring(0.4, 24, 12)));
    });
    CHECK(text == "/Hull all", "with fewer faces than a bumpy model: %s", text.c_str());

    text = foundIn([&](const UsdStageRefPtr& stage) {
        put(stage, "/Body", dome(1.0));
        put(stage, "/Hull", turned(dome(1.02)));
    });
    CHECK(text == "/Hull all", "of something open: %s", text.c_str());

    text = foundIn([&](const UsdStageRefPtr& stage) {
        put(stage, "/Body", body);
        put(stage, "/Black", hull);
        put(stage, "/White", turned(ring(0.39)));
    });
    CHECK(text == "/Black all, /White all", "two, one around the other: %s", text.c_str());

    text = foundIn([&](const UsdStageRefPtr& stage) {
        put(stage, "/Skin", body);
        put(stage, "/SkinHull", hull);
        put(stage, "/Coat", ring(0.42));
        put(stage, "/CoatHull", turned(ring(0.44)));
    });
    CHECK(text == "/SkinHull all, /CoatHull all", "under a coat with one of its own: %s", text.c_str());

    text = foundIn([&](const UsdStageRefPtr& stage) {
        put(stage, "/Skin", body);
        put(stage, "/Coat", joined({ring(0.38), turned(ring(0.37))}));
        put(stage, "/Hull", turned(ring(0.4)));
    });
    CHECK(text == "/Hull all", "around a coat that has a lining: %s", text.c_str());
}

USDCC_TEST(outline_hulls_not_found) {
    const Shape body = ring(0.35);
    std::string text = foundIn([&](const UsdStageRefPtr& stage) { put(stage, "/Body", joined({body, turned(ring(0.33))})); });
    CHECK(text.empty(), "the inside of a thick wall: %s", text.c_str());

    text = foundIn([&](const UsdStageRefPtr& stage) {
        put(stage, "/Skin", body);
        put(stage, "/Lining", turned(ring(0.37)));
        put(stage, "/Coat", ring(0.38));
    });
    CHECK(text.empty(), "a coat's lining: %s", text.c_str());

    text = foundIn([&](const UsdStageRefPtr& stage) {
        put(stage, "/Skin", body);
        put(stage, "/Coat", ring(0.37));
    });
    CHECK(text.empty(), "a coat: %s", text.c_str());

    text = foundIn([&](const UsdStageRefPtr& stage) {
        put(stage, "/Body", body);
        put(stage, "/Sky", turned(dome(20.0)));
    });
    CHECK(text.empty(), "a sky: %s", text.c_str());

    text = foundIn([&](const UsdStageRefPtr& stage) { put(stage, "/Body", turned(body)); });
    CHECK(text.empty(), "a model that is inside out: %s", text.c_str());

    text = foundIn([&](const UsdStageRefPtr& stage) {
        put(stage, "/Drink", body);
        put(stage, "/Glass", turned(body));
        put(stage, "/GlassOutside", ring(0.4));
    });
    CHECK(text.empty(), "a glass with a drink that touches it: %s", text.c_str());

    text = foundIn([](const UsdStageRefPtr&) {});
    CHECK(text.empty(), "an empty stage: %s", text.c_str());

    // Broken meshes are passed over: a face index past the points, counts that don't add up.
    text = foundIn([&](const UsdStageRefPtr& stage) {
        put(stage, "/Past", {{GfVec3f(0), GfVec3f(1, 0, 0), GfVec3f(0, 1, 0)}, {{0, 1, 7}}});
        put(stage, "/Counts", body).GetFaceVertexCountsAttr().Set(VtIntArray{3, 4});
        put(stage, "/Flat", {{GfVec3f(0), GfVec3f(1, 0, 0), GfVec3f(2, 0, 0)}, {{0, 1, 2}, {0, 1}}});
        put(stage, "/Nan", {{GfVec3f(0), GfVec3f(NAN, 0, 0), GfVec3f(0, 1, 0)}, {{0, 1, 2}}});
        UsdGeomMesh::Define(stage, SdfPath("/Empty"));
    });
    CHECK(text.empty(), "broken meshes: %s", text.c_str());
}

// Parts too flat to tell go with their material when the rest of it is outline, and parts that
// are plainly a model don't.
USDCC_TEST(outline_hulls_material_groups) {
    const Shape body = ring(0.35);
    const Shape card{{GfVec3f(3, 0, 0), GfVec3f(3.2f, 0, 0), GfVec3f(3.2f, 0.2f, 0), GfVec3f(3, 0.2f, 0)}, {{0, 1, 2, 3}}};
    Shape eye = dome(0.1);
    for (GfVec3f& point : eye.points) point += GfVec3f(4, 0, 0);
    const Shape line = joined({turned(ring(0.37)), card, eye});
    const UsdStageRefPtr stage = UsdStage::CreateInMemory();
    const UsdGeomMesh mesh = put(stage, "/Body", joined({body, line}));
    bind(mesh, "Skin", 0, 1152);
    bind(mesh, "Line", 1152, int(1152 + line.faces.size()));
    const std::vector<OutlineHull> hulls = findOutlineHulls(stage);
    CHECK(hulls.size() == 1 && hulls[0].faces.size() == 1153, "the ring's outline and the card, not the eye: %s", found(stage).c_str());
    CHECK(!hulls.empty() && hulls[0].faces.back() == 2304, "the card's face is the last");
}

USDCC_TEST(outline_hulls_remove_mesh) {
    const UsdStageRefPtr stage = UsdStage::CreateInMemory();
    put(stage, "/Body", ring(0.35));
    put(stage, "/Hull", turned(ring(0.37)));
    const OutlineRemoval removal = removeOutlineHulls(stage);
    CHECK(removal.deactivated == std::vector<SdfPath>{SdfPath("/Hull")}, "deactivated: %zu", removal.deactivated.size());
    CHECK(removal.cut.empty() && removal.skipped.empty() && removal.instances == 0, "and nothing else");
    CHECK(!stage->GetPrimAtPath(SdfPath("/Hull")).IsActive(), "it's off");
    CHECK(valueOf<VtIntArray>(UsdGeomMesh(stage->GetPrimAtPath(SdfPath("/Body"))).GetFaceVertexCountsAttr()).size() == 1152, "the model is as it was");
    const OutlineRemoval again = removeOutlineHulls(stage);
    CHECK(again.deactivated.empty() && again.cut.empty(), "a second time finds nothing");

    // Another mesh below the outline would go with it: only its faces do.
    const UsdStageRefPtr nested = UsdStage::CreateInMemory();
    put(nested, "/Hull", turned(ring(0.37)));
    put(nested, "/Hull/Body", ring(0.35));
    const OutlineRemoval emptied = removeOutlineHulls(nested);
    CHECK(emptied.deactivated.empty() && emptied.cut.size() == 1 && emptied.cut[0].second == 1152, "its faces are cut");
    const UsdGeomMesh hull(nested->GetPrimAtPath(SdfPath("/Hull")));
    CHECK(hull.GetPrim().IsActive() && valueOf<VtIntArray>(hull.GetFaceVertexCountsAttr()).empty() &&
              valueOf<VtIntArray>(hull.GetFaceVertexIndicesAttr()).empty(),
          "it has none left");
}

USDCC_TEST(outline_hulls_cut_faces) {
    const UsdStageRefPtr stage = UsdStage::CreateInMemory();
    // The outline first, so that every face that stays gets another number.
    const Shape pair = joined({turned(ring(0.37, 8, 4)), ring(0.35, 8, 4)});
    UsdGeomMesh mesh = put(stage, "/Body", pair);
    const UsdGeomSubset line = bind(mesh, "Line", 0, kFaces);
    const UsdGeomSubset skin = bind(mesh, "Skin", kFaces, 2 * kFaces);
    const UsdGeomSubset own = UsdGeomSubset::CreateGeomSubset(mesh, TfToken("Picked"), UsdGeomTokens->face, VtIntArray{3, 40, 63}, TfToken("picks"));
    const UsdGeomSubset pointsOnly = UsdGeomSubset::CreateGeomSubset(mesh, TfToken("Points"), UsdGeomTokens->point, VtIntArray{3, 40, 63}, TfToken("pins"));
    mesh.CreateHoleIndicesAttr().Set(VtIntArray{1, 33});

    const UsdGeomPrimvarsAPI primvars(mesh);
    const std::size_t corners = 8 * std::size_t(kFaces);
    VtVec2fArray uv(corners);
    for (std::size_t i = 0; i < corners; ++i) uv[i] = GfVec2f(float(i), 0);
    primvars.CreatePrimvar(TfToken("st"), SdfValueTypeNames->TexCoord2fArray, UsdGeomTokens->faceVarying).Set(uv);
    const UsdGeomPrimvar indexed = primvars.CreatePrimvar(TfToken("st1"), SdfValueTypeNames->TexCoord2fArray, UsdGeomTokens->faceVarying);
    indexed.Set(VtVec2fArray{GfVec2f(1, 1), GfVec2f(2, 2)});
    VtIntArray which(corners, 0);
    for (std::size_t i = corners / 2; i < corners; ++i) which[i] = 1;
    indexed.SetIndices(which);
    // Two values for each face, animated.
    const UsdGeomPrimvar heat = primvars.CreatePrimvar(TfToken("heat"), SdfValueTypeNames->FloatArray, UsdGeomTokens->uniform, 2);
    VtFloatArray heats(std::size_t(4 * kFaces));
    for (std::size_t i = 0; i < heats.size(); ++i) heats[i] = float(i);
    heat.Set(heats, 1.0);
    for (float& each : heats) each += 1000;
    heat.Set(heats, 2.0);
    heat.Set(VtFloatArray(heats.size(), 5.0f));
    const UsdGeomPrimvar perPoint = primvars.CreatePrimvar(TfToken("dirt"), SdfValueTypeNames->FloatArray, UsdGeomTokens->vertex);
    perPoint.Set(VtFloatArray(pair.points.size(), 1.0f));
    const UsdGeomPrimvar broken = primvars.CreatePrimvar(TfToken("broken"), SdfValueTypeNames->FloatArray, UsdGeomTokens->uniform);
    broken.Set(VtFloatArray(5, 1.0f));
    VtVec3fArray normals(corners);
    for (std::size_t i = 0; i < corners; ++i) normals[i] = GfVec3f(float(i));
    mesh.CreateNormalsAttr().Set(normals);
    mesh.SetNormalsInterpolation(UsdGeomTokens->faceVarying);

    const OutlineRemoval removal = removeOutlineHulls(stage);
    CHECK(removal.deactivated.empty() && removal.skipped.empty(), "nothing is off or skipped");
    CHECK(removal.cut.size() == 1 && removal.cut[0].first == SdfPath("/Body") && removal.cut[0].second == std::size_t(kFaces), "32 faces cut");

    CHECK(valueOf<VtIntArray>(mesh.GetFaceVertexCountsAttr()) == VtIntArray(std::size_t(kFaces), 4), "the model's faces stay");
    const VtIntArray indices = valueOf<VtIntArray>(mesh.GetFaceVertexIndicesAttr());
    VtIntArray expected;
    for (std::size_t face = kFaces; face < pair.faces.size(); ++face) {
        for (const int index : pair.faces[face]) expected.push_back(index);
    }
    CHECK(indices == expected, "with the points they had");
    CHECK(valueOf<VtVec3fArray>(mesh.GetPointsAttr()).size() == pair.points.size(), "all points stay");

    const VtVec2fArray uvLeft = valueOf<VtVec2fArray>(primvars.GetPrimvar(TfToken("st")).GetAttr());
    CHECK(uvLeft.size() == corners / 2 && uvLeft[0] == uv[corners / 2] && uvLeft.back() == uv.back(), "UVs: %zu", uvLeft.size());
    CHECK(valueOf<VtVec2fArray>(indexed.GetAttr()).size() == 2 && valueOf<VtIntArray>(indexed.GetIndicesAttr()) == VtIntArray(corners / 2, 1),
          "indexed UVs lose indices only");
    const VtFloatArray heat1 = valueOf<VtFloatArray>(heat.GetAttr(), 1.0);
    const VtFloatArray heat2 = valueOf<VtFloatArray>(heat.GetAttr(), 2.0);
    CHECK(heat1.size() == std::size_t(2 * kFaces) && heat1[0] == 64.0f && heat1.back() == 127.0f, "two values a face: %zu", heat1.size());
    CHECK(heat2.size() == std::size_t(2 * kFaces) && heat2[0] == 1064.0f, "at each time");
    CHECK(valueOf<VtFloatArray>(heat.GetAttr()) == VtFloatArray(std::size_t(2 * kFaces), 5.0f), "and at the default one");
    CHECK(valueOf<VtFloatArray>(perPoint.GetAttr()).size() == pair.points.size(), "values of points stay");
    CHECK(valueOf<VtFloatArray>(broken.GetAttr()).size() == 5, "a primvar that didn't fit stays");
    const VtVec3fArray normalsLeft = valueOf<VtVec3fArray>(mesh.GetNormalsAttr());
    CHECK(normalsLeft.size() == corners / 2 && normalsLeft[0] == normals[corners / 2], "normals: %zu", normalsLeft.size());

    CHECK(valueOf<VtIntArray>(mesh.GetHoleIndicesAttr()) == VtIntArray{1}, "holes are renumbered");
    CHECK(valueOf<VtIntArray>(skin.GetIndicesAttr()) == numbers(0, kFaces), "the model's subset is renumbered");
    CHECK(valueOf<VtIntArray>(own.GetIndicesAttr()) == (VtIntArray{8, 31}), "one of another family too");
    CHECK(valueOf<VtIntArray>(pointsOnly.GetIndicesAttr()) == (VtIntArray{3, 40, 63}), "one of points stays");
    CHECK(!line.GetPrim().IsActive(), "the outline's own is off");
    const VtValue lineLeft = stage->GetRootLayer()->GetField(SdfPath("/Body/Line.indices"), SdfFieldKeys->Default);
    CHECK(lineLeft.IsHolding<VtIntArray>() && lineLeft.UncheckedGet<VtIntArray>().empty(), "and empty");
    CHECK(found(stage).empty(), "nothing is left to find: %s", found(stage).c_str());
}

// The edits go to the edit target, over what a weaker layer has.
USDCC_TEST(outline_hulls_layers) {
    const SdfLayerRefPtr weak = SdfLayer::CreateAnonymous(".usda");
    {
        const UsdStageRefPtr source = UsdStage::Open(weak);
        put(source, "/Pair", smallPair());
        put(source, "/Alone/Body", ring(0.35));
        put(source, "/Alone/Hull", turned(ring(0.37)));
    }
    std::string before;
    weak->ExportToString(&before);

    const SdfLayerRefPtr root = SdfLayer::CreateAnonymous(".usda");
    root->InsertSubLayerPath(weak->GetIdentifier());
    const UsdStageRefPtr stage = UsdStage::Open(root);
    OutlineRemoval removal = removeOutlineHulls(stage);
    CHECK(removal.cut.size() == 1 && removal.deactivated.size() == 1, "both are done over the sublayer");
    CHECK(valueOf<VtIntArray>(UsdGeomMesh(stage->GetPrimAtPath(SdfPath("/Pair"))).GetFaceVertexCountsAttr()).size() == std::size_t(kFaces), "and show");
    std::string after;
    weak->ExportToString(&after);
    CHECK(before == after, "the sublayer is as it was");

    // With the sublayer as the edit target, the root layer's opinions would hide the edits.
    const SdfLayerRefPtr strong = SdfLayer::CreateAnonymous(".usda");
    const UsdStageRefPtr covered = UsdStage::Open(strong);
    strong->InsertSubLayerPath(weak->GetIdentifier());
    put(covered, "/Pair", smallPair());
    covered->GetPrimAtPath(SdfPath("/Alone/Hull")).SetActive(true);
    covered->SetEditTarget(UsdEditTarget(weak));
    removal = removeOutlineHulls(covered);
    CHECK(removal.cut.empty() && removal.deactivated.empty() && removal.skipped.size() == 2, "both are skipped: %zu", removal.skipped.size());
    CHECK(!removal.skipped.empty() && removal.skipped[0].second.find("stronger layer") != std::string::npos, "with why");
    weak->ExportToString(&after);
    CHECK(before == after, "and nothing is written");

    // A locked edit target, and faces that change over time.
    root->Clear();
    root->InsertSubLayerPath(weak->GetIdentifier());
    root->SetPermissionToEdit(false);
    removal = removeOutlineHulls(stage);
    root->SetPermissionToEdit(true);
    CHECK(removal.skipped.size() == 2 && removal.skipped[0].second.find("locked") != std::string::npos, "a locked layer: %zu", removal.skipped.size());
    const UsdAttribute counts = UsdGeomMesh(stage->GetPrimAtPath(SdfPath("/Pair"))).GetFaceVertexCountsAttr();
    const VtIntArray same = valueOf<VtIntArray>(counts);
    counts.Set(same, 1.0);
    counts.Set(same, 2.0);
    removal = removeOutlineHulls(stage);
    CHECK(removal.deactivated.size() == 1 && removal.skipped.size() == 1 && removal.skipped[0].second == "Its faces are animated.", "animated faces");
}

// The edits go into the variant being edited, and a mesh in an instance is left out.
USDCC_TEST(outline_hulls_variants_and_instances) {
    const UsdStageRefPtr stage = UsdStage::CreateInMemory();
    const UsdPrim model = stage->DefinePrim(SdfPath("/Model"), TfToken("Xform"));
    UsdVariantSet looks = model.GetVariantSets().AddVariantSet("look");
    looks.AddVariant("lined");
    looks.AddVariant("plain");
    looks.SetVariantSelection("plain");
    put(stage, "/Model/Pair", smallPair());
    put(stage, "/Outside", smallPair());
    {
        // What the root layer has is stronger than a variant: the mesh is in the variants.
        const SdfLayerHandle layer = stage->GetRootLayer();
        for (const char* const variant : {"lined", "plain"}) {
            const SdfPath to = SdfPath("/Model").AppendVariantSelection("look", variant).AppendChild(TfToken("Pair"));
            SdfCopySpec(layer, SdfPath("/Model/Pair"), layer, to);
        }
        stage->RemovePrim(SdfPath("/Model/Pair"));
    }
    stage->SetEditTarget(looks.GetVariantEditTarget());
    const OutlineRemoval removal = removeOutlineHulls(stage);
    CHECK(removal.cut.size() == 1 && removal.cut[0].first == SdfPath("/Model/Pair"), "the variant's mesh is cut");
    CHECK(removal.skipped.size() == 1 && removal.skipped[0].first == SdfPath("/Outside"), "the variant doesn't reach the other");
    const auto faces = [&] { return valueOf<VtIntArray>(UsdGeomMesh(stage->GetPrimAtPath(SdfPath("/Model/Pair"))).GetFaceVertexCountsAttr()).size(); };
    CHECK(faces() == std::size_t(kFaces), "in the variant shown: %zu", faces());
    stage->SetEditTarget(stage->GetRootLayer());
    looks.SetVariantSelection("lined");
    CHECK(faces() == std::size_t(2 * kFaces), "and not in the other: %zu", faces());

    // What the root layer says of the mesh itself is stronger than its variants.
    stage->SetEditTarget(stage->GetRootLayer());
    const UsdAttribute direct = UsdGeomMesh(stage->GetPrimAtPath(SdfPath("/Model/Pair"))).GetFaceVertexCountsAttr();
    direct.Set(valueOf<VtIntArray>(direct));
    stage->SetEditTarget(looks.GetVariantEditTarget());
    const OutlineRemoval hidden = removeOutlineHulls(stage);
    CHECK(hidden.cut.empty() && hidden.skipped.size() == 2 && hidden.skipped[0].second.find("outside the variant") != std::string::npos,
          "a variant's edit that wouldn't show is refused: %s", hidden.skipped.empty() ? "" : hidden.skipped[0].second.c_str());

    const UsdStageRefPtr instanced = UsdStage::CreateInMemory();
    put(instanced, "/Source/Pair", smallPair());
    instanced->GetPrimAtPath(SdfPath("/Source")).SetSpecifier(SdfSpecifierClass);
    const UsdPrim copy = instanced->DefinePrim(SdfPath("/Copy"));
    copy.GetReferences().AddInternalReference(SdfPath("/Source"));
    copy.SetInstanceable(true);
    const OutlineRemoval left = removeOutlineHulls(instanced);
    CHECK(left.cut.empty() && left.skipped.empty() && left.instances == 1, "an instance is counted: %zu", left.instances);
}
