#pragma once

// What is different between two stages (docs/in-progress/STAGE_DIFF.md). Qt-free: the Stage Diff
// panel and `usdcc_node diff` show the same list of changes, and the text and JSON lines here are
// what both write.

#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/common.h>
#include <pxr/usd/usd/prim.h>

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace usdcc::usd::diff {

enum class ChangeKind {
    Added,
    Removed,
    Changed
};

// "added", "removed", "changed".
const char* kindId(ChangeKind kind);

// An array of more than kArrayValuesShown elements, instead of its values.
struct ArraySummary {
    size_t oldLength = 0;
    size_t newLength = 0;
    // Elements that differ; only counted when both have the same length.
    size_t changed = 0;
    // The largest difference between two elements, for numbers and vectors (the length of the
    // difference, for vectors and matrices).
    std::optional<double> maxDelta;
    // The first element that differs, when both have the same length.
    std::optional<size_t> firstIndex;
};

// Time samples, instead of their values.
struct SamplesSummary {
    std::vector<double> added;    // in B only
    std::vector<double> removed;  // in A only
    std::vector<double> changed;  // in both, with different values
};

// A list (applied schemas, composition arcs, connections, targets), as its items added and
// removed, not its two values.
struct ListSummary {
    std::vector<std::string> added;
    std::vector<std::string> removed;
};

struct Change {
    ChangeKind kind = ChangeKind::Changed;
    // A prim or property path; the absolute root for the stage's own metadata.
    PXR_NS::SdfPath path;
    // What changed: "prim" or "property" for one added or removed, "default", "timeSamples",
    // "typeName", "variant:<set>", "references", a metadata name...
    std::string field;
    // The value's USD type ("double", "point3f[]"); for an added or removed prim, its type name;
    // for an added or removed property, "rel" or its value type.
    std::string type;
    // The values as USDA writes them. Empty when there's none on that side, or when a summary
    // stands for them.
    std::string oldValue;
    std::string newValue;
    std::optional<ArraySummary> array;
    std::optional<SamplesSummary> samples;
    std::optional<ListSummary> list;
    // An added or removed prim: how many prims below it (which aren't listed).
    size_t below = 0;
};

struct Options {
    // Floating-point values (and their vectors, matrices and arrays) closer than this are equal.
    // 0: compared exactly.
    double tolerance = 0.0;
    // Walk into instances (as instance proxies) and compare what's inside them.
    bool instances = false;
    // Stop after this many changes; 0 for no limit.
    size_t maxChanges = 0;
    // Compare the root layers' specs, not the composed stages (docs/in-progress/STAGE_DIFF.md §7).
    bool layers = false;
};

struct Summary {
    size_t primsAdded = 0;
    size_t primsRemoved = 0;
    // Prims in both with a change of their own or on one of their properties.
    size_t primsChanged = 0;
    // Properties added, removed or changed.
    size_t propertiesChanged = 0;
    // Changes to the stage's own metadata (the layer's, comparing layers).
    size_t stageChanged = 0;
    // Options::maxChanges was reached: there may be more.
    bool truncated = false;
    bool cancelled = false;

    bool different() const { return primsAdded + primsRemoved + primsChanged + propertiesChanged + stageChanged > 0; }
};

// Arrays of up to this many elements are written whole; longer ones are summarized.
constexpr size_t kArrayValuesShown = 16;

// Compares stage `a` with stage `b`, prims matched by path, in steps, so that a caller can
// show progress and cancel. Reads both stages: nothing may edit them meanwhile. Changes are in
// the order of a walk of both stages: the stage's metadata first, then each prim (its own
// fields, then its properties by name, then its children by name).
//
// With Options::layers, or given two layers, it compares specs instead (§7): every field of
// every prim, property and variant spec, list ops as their items, and the order of children
// when only that differs. Variant specs come after their prim's children, by their path
// (/World/Cube{look=red}).
class StageDiff {
public:
    // `root`: compare only the prims at and below it (the whole stage by default, with the
    // stage's metadata).
    StageDiff(PXR_NS::UsdStageRefPtr a, PXR_NS::UsdStageRefPtr b, Options options = {},
              PXR_NS::SdfPath root = PXR_NS::SdfPath::AbsoluteRootPath());
    // Two layers' specs: Options::layers is implied.
    StageDiff(PXR_NS::SdfLayerHandle a, PXR_NS::SdfLayerHandle b, Options options = {},
              PXR_NS::SdfPath root = PXR_NS::SdfPath::AbsoluteRootPath());
    ~StageDiff();
    StageDiff(const StageDiff&) = delete;
    StageDiff& operator=(const StageDiff&) = delete;

    // Compares for about `milliseconds`. False once there's nothing left.
    bool step(double milliseconds = 50.0);
    // step() until there's nothing left.
    void runAll();
    // Ends the diff with what it has.
    void cancel();
    bool isDone() const;

    // Prims compared so far, and the prims of the larger stage (counted at the start, so an
    // estimate for progress only).
    size_t comparedPrims() const { return m_compared; }
    size_t estimatedPrims() const { return m_estimated; }

    const std::vector<Change>& changes() const { return m_changes; }
    const Summary& summary() const { return m_summary; }

private:
    struct Pair {
        PXR_NS::UsdPrim a;
        PXR_NS::UsdPrim b;
    };
    void startLayers(const PXR_NS::SdfPath& root);
    void compareSpec(const PXR_NS::SdfPath& path);
    void compareFields(const PXR_NS::SdfPath& path, const std::string& type);
    void compareChildOrder(const PXR_NS::SdfPath& path, const PXR_NS::TfToken& field);
    void comparePair(const Pair& pair);
    void compareStage();
    void compareProperties(const PXR_NS::UsdPrim& a, const PXR_NS::UsdPrim& b);
    void add(Change change);

    PXR_NS::UsdStageRefPtr m_a;
    PXR_NS::UsdStageRefPtr m_b;
    Options m_options;
    std::vector<Pair> m_stack;  // still to compare, the next one last
    PXR_NS::SdfLayerHandle m_layerA;  // comparing layers
    PXR_NS::SdfLayerHandle m_layerB;
    std::vector<PXR_NS::SdfPath> m_specs;  // still to compare, the next one last
    std::vector<Change> m_changes;
    Summary m_summary;
    size_t m_compared = 0;
    size_t m_estimated = 0;
    // For counting changed prims and properties once each.
    PXR_NS::SdfPath m_lastPrim;
    PXR_NS::SdfPath m_lastProperty;
};

// A value as USDA writes it: strings and tokens quoted, asset paths in @, arrays in [].
std::string usdaText(const PXR_NS::VtValue& value);

// Text output (docs/in-progress/STAGE_DIFF.md §5.1): one line per change, without a newline.
std::string textLine(const Change& change);
// Its parts: what changed ("time samples", "variant look"; empty for a value, an added or
// removed prim or property), and how ("1 -> 2", "3 of 40 elements, ...", "Xform, and 2 prims
// below").
std::string fieldText(const Change& change);
std::string valuesText(const Change& change);
// "3 prims added, 1 removed, 6 changed, 9 properties changed (a.usda, b.usdc)"; "no differences
// (a.usda, b.usdc)" when there are none.
std::string summaryLine(const Summary& summary, const std::string& a, const std::string& b);

// JSON Lines output (§5.2), one object without a newline each.
constexpr int kJsonFormat = 1;
std::string jsonStart(const std::string& mode, const std::string& a, const std::string& b);
std::string jsonLine(const Change& change);
std::string jsonDone(const Summary& summary);

}  // namespace usdcc::usd::diff
