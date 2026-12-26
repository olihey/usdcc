// Stage Diff (docs/in-progress/STAGE_DIFF.md phase 1): what StageDiff finds between two stages, and
// the text and JSON lines it's written as.
#include "test_harness.h"

#include "usdcc/usd/stage_diff.h"

#include <pxr/usd/sdf/fileFormat.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>

#include <algorithm>
#include <string>
#include <vector>

using namespace PXR_NS;
using namespace usdcc::usd::diff;

namespace {

UsdStageRefPtr stageFrom(const std::string& usda) {
    SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
    if (!layer->ImportFromString(usda)) return {};
    return UsdStage::Open(layer);
}

// Text lines of the changes between two stages given as USDA, without the "#usda 1.0" line.
std::vector<std::string> diffLines(const std::string& a, const std::string& b, Options options = {}) {
    UsdStageRefPtr sa = stageFrom("#usda 1.0\n" + a);
    UsdStageRefPtr sb = stageFrom("#usda 1.0\n" + b);
    StageDiff diff(sa, sb, options);
    diff.runAll();
    std::vector<std::string> lines;
    for (const Change& change : diff.changes()) lines.push_back(textLine(change));
    return lines;
}

std::string joined(const std::vector<std::string>& lines) {
    std::string out;
    for (const std::string& line : lines) out += "\n    " + line;
    return out.empty() ? "\n    (none)" : out;
}

bool has(const std::vector<std::string>& lines, const std::string& line) {
    return std::find(lines.begin(), lines.end(), line) != lines.end();
}

}  // namespace

USDCC_TEST(StageDiffSameStageHasNoChanges) {
    const std::string usda = R"(
(
    upAxis = "Z"
)
def Xform "World" {
    def Cube "Cube" {
        double size = 2
    }
}
)";
    const auto lines = diffLines(usda, usda);
    CHECK(lines.empty(), "expected none:%s", joined(lines).c_str());
}

USDCC_TEST(StageDiffPrimsAddedAndRemoved) {
    const auto lines = diffLines(R"(
def Xform "World" {
    def Xform "Props" {
        def Cube "A" {}
        def Cube "B" {
            def Sphere "C" {}
        }
    }
}
)",
                                 R"(
def Xform "World" {
    def Sphere "Sphere" {}
}
)");
    CHECK(lines.size() == 2, "two changes:%s", joined(lines).c_str());
    CHECK(has(lines, "- /World/Props (Xform, and 3 prims below)"), "%s", joined(lines).c_str());
    CHECK(has(lines, "+ /World/Sphere (Sphere)"), "%s", joined(lines).c_str());
}

USDCC_TEST(StageDiffPrimFields) {
    const auto lines = diffLines(R"(
def Xform "World" (kind = "group") {
    def Cube "Cube" (
        variants = { string look = "red" }
        prepend variantSets = "look"
    ) {
        variantSet "look" = { "red" {} "blue" {} }
    }
}
)",
                                 R"(
def Xform "World" (
    kind = "assembly"
    active = false
) {
}
)");
    CHECK(has(lines, "~ /World: active: true -> false"), "%s", joined(lines).c_str());
    CHECK(has(lines, "~ /World: kind: \"group\" -> \"assembly\""), "%s", joined(lines).c_str());
    // Inactive, so it has no children: the cube is removed.
    CHECK(has(lines, "- /World/Cube (Cube)"), "%s", joined(lines).c_str());

    const auto variants = diffLines(R"(
def Cube "Cube" (
    variants = { string look = "red" }
    prepend variantSets = "look"
) {
    variantSet "look" = { "red" {} "blue" {} }
}
)",
                                    R"(
def Sphere "Cube" (
    variants = { string look = "blue" }
    prepend variantSets = "look"
    prepend apiSchemas = ["MaterialBindingAPI"]
) {
    variantSet "look" = { "red" {} "blue" {} }
}
)");
    CHECK(has(variants, "~ /Cube: variant look: \"red\" -> \"blue\""), "%s", joined(variants).c_str());
    CHECK(has(variants, "~ /Cube: typeName: \"Cube\" -> \"Sphere\""), "%s", joined(variants).c_str());
    CHECK(has(variants, "+ /Cube: apiSchemas: + MaterialBindingAPI"), "%s", joined(variants).c_str());
}

USDCC_TEST(StageDiffStageMetadata) {
    const auto lines = diffLines(R"(
(
    upAxis = "Y"
    metersPerUnit = 0.01
)
)",
                                 R"(
(
    upAxis = "Z"
    metersPerUnit = 0.01
    startTimeCode = 1
)
)");
    CHECK(lines.size() == 2, "two changes:%s", joined(lines).c_str());
    CHECK(has(lines, "~ /: upAxis: \"Y\" -> \"Z\""), "%s", joined(lines).c_str());
    CHECK(has(lines, "+ /: startTimeCode: 1"), "%s", joined(lines).c_str());
}

USDCC_TEST(StageDiffValues) {
    const auto lines = diffLines(R"(
def Cube "Cube" {
    double size = 1
    color3f[] primvars:displayColor = [(1, 0, 0)] (interpolation = "constant")
    token visibility = "inherited"
    custom string note = "old"
    rel material:binding = </Looks/A>
}
)",
                                 R"(
def Cube "Cube" {
    double size = 2
    color3f[] primvars:displayColor = [(0, 1, 0)] (interpolation = "uniform")
    token visibility = "inherited"
    custom string label = "new"
    rel material:binding = </Looks/B>
}
)");
    CHECK(has(lines, "~ /Cube.size (double): 1 -> 2"), "%s", joined(lines).c_str());
    CHECK(has(lines, "~ /Cube.primvars:displayColor (color3f[]): [(1, 0, 0)] -> [(0, 1, 0)]"), "%s", joined(lines).c_str());
    CHECK(has(lines, "~ /Cube.primvars:displayColor: interpolation: \"constant\" -> \"uniform\""), "%s", joined(lines).c_str());
    CHECK(has(lines, "- /Cube.note (string)"), "%s", joined(lines).c_str());
    CHECK(has(lines, "+ /Cube.label (string)"), "%s", joined(lines).c_str());
    CHECK(has(lines, "~ /Cube.material:binding: targets: + </Looks/B>, - </Looks/A>"), "%s", joined(lines).c_str());
    for (const std::string& line : lines) CHECK(line.find("visibility") == std::string::npos, "%s", line.c_str());
}

USDCC_TEST(StageDiffTolerance) {
    const std::string a = "def Cube \"Cube\" {\n double size = 1\n float3 xformOp:translate = (0, 1, 2)\n}\n";
    const std::string b = "def Cube \"Cube\" {\n double size = 1.0000001\n float3 xformOp:translate = (0, 1, 2.0000005)\n}\n";
    CHECK(diffLines(a, b).size() == 2, "exact: two changes:%s", joined(diffLines(a, b)).c_str());
    Options loose;
    loose.tolerance = 1e-5;
    CHECK(diffLines(a, b, loose).empty(), "within the tolerance:%s", joined(diffLines(a, b, loose)).c_str());
}

USDCC_TEST(StageDiffLargeArraysAreSummarised) {
    auto mesh = [](int changedFrom, double by, int count) {
        std::string points = "[";
        for (int i = 0; i < count; ++i) {
            if (i) points += ", ";
            points += "(" + std::to_string(i) + ", 0, " + (i >= changedFrom ? std::to_string(by) : std::string("0")) + ")";
        }
        return "def Mesh \"Mesh\" {\n point3f[] points = " + points + "]\n}\n";
    };
    const auto lines = diffLines(mesh(1000, 0, 40), mesh(37, 0.5, 40));
    CHECK(has(lines, "~ /Mesh.points (point3f[]): 3 of 40 elements, largest difference 0.5, first at 37"), "%s",
          joined(lines).c_str());
    const auto longer = diffLines(mesh(1000, 0, 40), mesh(1000, 0, 41));
    CHECK(has(longer, "~ /Mesh.points (point3f[]): 40 -> 41 elements"), "%s", joined(longer).c_str());
}

USDCC_TEST(StageDiffTimeSamples) {
    const auto lines = diffLines(R"(
def Xform "Ball" {
    double3 xformOp:translate.timeSamples = { 1: (0, 0, 0), 10: (0, 1, 0), 11: (0, 2, 0), 12: (0, 3, 0), 20: (0, 4, 0) }
}
)",
                                 R"(
def Xform "Ball" {
    double3 xformOp:translate.timeSamples = { 1: (0, 0, 0), 10: (0, 9, 0), 11: (0, 9, 0), 12: (0, 9, 0), 40: (0, 4, 0) }
}
)");
    CHECK(lines.size() == 1, "one change:%s", joined(lines).c_str());
    CHECK(has(lines, "~ /Ball.xformOp:translate (double3): time samples: 3 changed, 1 added, 1 removed (frames 10-12, 20, 40)"),
          "%s", joined(lines).c_str());
}

USDCC_TEST(StageDiffInternalReferenceChange) {
    const std::string models = R"(
def Xform "Models" {
    def Cube "Small" {
        double size = 1
    }
    def Cube "Big" {
        double size = 4
    }
}
)";
    const auto lines = diffLines(models + "def \"Thing\" (prepend references = </Models/Small>) {}\n",
                                 models + "def \"Thing\" (prepend references = </Models/Big>) {}\n");
    CHECK(has(lines, "~ /Thing: references: + </Models/Big>, - </Models/Small>"), "%s", joined(lines).c_str());
    // What came through the reference differs too.
    CHECK(has(lines, "~ /Thing.size (double): 1 -> 4"), "%s", joined(lines).c_str());
}

USDCC_TEST(StageDiffInstances) {
    auto stage = [](double size) {
        return "def Xform \"Proto\" {\n def Cube \"Geo\" {\n double size = " + std::to_string(size) +
               "\n }\n}\n"
               "def \"Instance\" (\n instanceable = true\n prepend references = </Proto>\n) {}\n";
    };
    // The prototype differs, so does the instance's contents; only seen with `instances`.
    const auto shallow = diffLines(stage(1), stage(2));
    CHECK(has(shallow, "~ /Proto/Geo.size (double): 1 -> 2"), "%s", joined(shallow).c_str());
    CHECK(!has(shallow, "~ /Instance/Geo.size (double): 1 -> 2"), "%s", joined(shallow).c_str());
    Options deep;
    deep.instances = true;
    const auto lines = diffLines(stage(1), stage(2), deep);
    CHECK(has(lines, "~ /Instance/Geo.size (double): 1 -> 2"), "%s", joined(lines).c_str());
}

USDCC_TEST(StageDiffSummaryAndOrder) {
    UsdStageRefPtr a = stageFrom("#usda 1.0\ndef \"B\" {\n int x = 1\n int y = 1\n}\ndef \"A\" {}\n");
    UsdStageRefPtr b = stageFrom("#usda 1.0\ndef \"B\" {\n int x = 2\n int y = 2\n}\ndef \"C\" {}\n");
    StageDiff diff(a, b);
    diff.runAll();
    const Summary& s = diff.summary();
    CHECK(s.primsAdded == 1 && s.primsRemoved == 1 && s.primsChanged == 1 && s.propertiesChanged == 2,
          "added %zu removed %zu changed %zu properties %zu", s.primsAdded, s.primsRemoved, s.primsChanged, s.propertiesChanged);
    CHECK(summaryLine(s, "a.usda", "b.usda") == "1 prim added, 1 removed, 1 changed, 2 properties changed (a.usda, b.usda)", "%s",
          summaryLine(s, "a.usda", "b.usda").c_str());
    std::vector<std::string> paths;
    for (const Change& change : diff.changes()) paths.push_back(change.path.GetString());
    const std::vector<std::string> expected = {"/A", "/B.x", "/B.y", "/C"};
    CHECK(paths == expected, "in path order:%s", joined(paths).c_str());

    Options capped;
    capped.maxChanges = 2;
    StageDiff limited(a, b, capped);
    limited.runAll();
    CHECK(limited.changes().size() == 2 && limited.summary().truncated, "stopped at 2: %zu", limited.changes().size());

    StageDiff same(a, a);
    same.runAll();
    CHECK(summaryLine(same.summary(), "a", "a") == "no differences (a, a)", "%s", summaryLine(same.summary(), "a", "a").c_str());
}

USDCC_TEST(StageDiffJson) {
    Change change;
    change.kind = ChangeKind::Changed;
    change.path = SdfPath("/World/Cube.size");
    change.field = "default";
    change.type = "double";
    change.oldValue = "1";
    change.newValue = "2";
    // Raw strings outside CHECK(): MSVC's preprocessor mistakes \" in one for an escape.
    const std::string changed =
        R"({"event":"change","change":"changed","path":"/World/Cube.size","field":"default","type":"double","old":"1","new":"2"})";
    CHECK(jsonLine(change) == changed, "%s", jsonLine(change).c_str());

    Change tricky;
    tricky.kind = ChangeKind::Added;
    tricky.path = SdfPath("/A");
    tricky.field = "documentation";
    tricky.newValue = "\"say \\\"hi\\\"\"\n";
    const std::string escaped = R"({"event":"change","change":"added","path":"/A","field":"documentation","new":"\"say \\\"hi\\\"\"\n"})";
    CHECK(jsonLine(tricky) == escaped, "%s", jsonLine(tricky).c_str());

    Change array;
    array.path = SdfPath("/Mesh.points");
    array.field = "default";
    array.array = ArraySummary{50000, 50000, 1204, 0.5, 817};
    const std::string arrayJson = R"("array":{"oldLength":50000,"newLength":50000,"changed":1204,"maxDelta":0.5,"firstIndex":817})";
    CHECK(jsonLine(array).find(arrayJson) != std::string::npos, "%s", jsonLine(array).c_str());

    const std::string start = R"({"event":"start","format":1,"mode":"stage","a":"a.usda","b":"b.usdc"})";
    CHECK(jsonStart("stage", "a.usda", "b.usdc") == start, "%s", jsonStart("stage", "a.usda", "b.usdc").c_str());
    Summary summary;
    summary.primsAdded = 3;
    const std::string done =
        R"({"event":"done","primsAdded":3,"primsRemoved":0,"primsChanged":0,"propertiesChanged":0,"stageChanged":0,"different":true})";
    CHECK(jsonDone(summary) == done, "%s", jsonDone(summary).c_str());
}

USDCC_TEST(StageDiffUsdaText) {
    CHECK(usdaText(VtValue(TfToken("Y"))) == "\"Y\"", "%s", usdaText(VtValue(TfToken("Y"))).c_str());
    CHECK(usdaText(VtValue(true)) == "true", "%s", usdaText(VtValue(true)).c_str());
    CHECK(usdaText(VtValue(SdfAssetPath("./tex/wood.png"))) == "@./tex/wood.png@", "%s",
          usdaText(VtValue(SdfAssetPath("./tex/wood.png"))).c_str());
    CHECK(usdaText(VtValue(0.1)) == "0.1", "%s", usdaText(VtValue(0.1)).c_str());
    VtArray<std::string> strings = {"a", "b"};
    CHECK(usdaText(VtValue(strings)) == "[\"a\", \"b\"]", "%s", usdaText(VtValue(strings)).c_str());
}

// --- Comparing layers (§7) ---------------------------------------------------------------------

namespace {
std::vector<std::string> layerLines(const std::string& a, const std::string& b) {
    SdfLayerRefPtr la = SdfLayer::CreateAnonymous(".usda");
    SdfLayerRefPtr lb = SdfLayer::CreateAnonymous(".usda");
    la->ImportFromString("#usda 1.0\n" + a);
    lb->ImportFromString("#usda 1.0\n" + b);
    StageDiff diff{SdfLayerHandle(la), SdfLayerHandle(lb)};
    diff.runAll();
    std::vector<std::string> lines;
    for (const Change& change : diff.changes()) lines.push_back(textLine(change));
    return lines;
}
}  // namespace

USDCC_TEST(StageDiffLayersListOps) {
    const auto lines = layerLines(R"(
def "Thing" (
    prepend references = @./a.usda@</A>
    prepend apiSchemas = ["MaterialBindingAPI"]
) {
}
)",
                                  R"(
def "Thing" (
    prepend references = [@./a.usda@</A>, @./b.usda@ (offset = 10)]
    delete apiSchemas = ["MaterialBindingAPI"]
) {
}
)");
    CHECK(has(lines, "~ /Thing: references: + prepend @./b.usda@ (offset = 10)"), "%s", joined(lines).c_str());
    CHECK(has(lines, "~ /Thing: apiSchemas: + delete MaterialBindingAPI, - prepend MaterialBindingAPI"), "%s", joined(lines).c_str());
}

USDCC_TEST(StageDiffLayersSpecs) {
    const auto lines = layerLines(R"(
(
    upAxis = "Y"
)
def Xform "A" {
}
def Xform "B" {
}
def "Cube" (
    variants = { string look = "red" }
    prepend variantSets = "look"
) {
    variantSet "look" = {
        "red" {
            double size = 1
        }
    }
}
)",
                                  R"(
(
    upAxis = "Z"
    subLayers = [@./anim.usda@]
)
def Xform "B" {
}
over "A" {
}
def "Cube" (
    variants = { string look = "blue" }
    prepend variantSets = "look"
) {
    variantSet "look" = {
        "red" {
            double size = 2
        }
        "blue" {
        }
    }
}
)");
    CHECK(has(lines, "~ /: upAxis: \"Y\" -> \"Z\""), "%s", joined(lines).c_str());
    CHECK(has(lines, "+ /: subLayers: + @./anim.usda@"), "%s", joined(lines).c_str());
    CHECK(has(lines, "~ /: order of children: [\"A\", \"B\", \"Cube\"] -> [\"B\", \"A\", \"Cube\"]"), "%s", joined(lines).c_str());
    CHECK(has(lines, "~ /A: specifier: def -> over"), "%s", joined(lines).c_str());
    CHECK(has(lines, "- /A: typeName: \"Xform\""), "%s", joined(lines).c_str());
    CHECK(lines.size() == 8, "no identity sublayer offsets:%s", joined(lines).c_str());
    CHECK(has(lines, "~ /Cube: variant look: \"red\" -> \"blue\""), "%s", joined(lines).c_str());
    CHECK(has(lines, "+ /Cube{look=blue}"), "%s", joined(lines).c_str());
    CHECK(has(lines, "~ /Cube{look=red}.size (double): 1 -> 2"), "%s", joined(lines).c_str());
}

USDCC_TEST(StageDiffLayersOnlyTheRootLayer) {
    const std::string models = R"(
def Xform "Models" {
    def Cube "Small" {
        double size = 1
    }
    def Cube "Big" {
        double size = 4
    }
}
)";
    Options layers;
    layers.layers = true;
    const auto lines = diffLines(models + "def \"Thing\" (\n prepend references = </Models/Small>\n) {\n}\n",
                                 models + "def \"Thing\" (\n prepend references = </Models/Big>\n) {\n}\n", layers);
    CHECK(lines.size() == 1 && has(lines, "~ /Thing: references: + prepend </Models/Big>, - prepend </Models/Small>"),
          "the authored change only:%s", joined(lines).c_str());

    const auto samples = layerLines("def \"Ball\" {\n double x.timeSamples = { 1: 0, 2: 1 }\n}\n",
                                    "def \"Ball\" {\n double x.timeSamples = { 1: 0, 2: 5, 3: 1 }\n}\n");
    CHECK(has(samples, "~ /Ball.x (double): time samples: 1 changed, 1 added (frames 2-3)"), "%s", joined(samples).c_str());
}
