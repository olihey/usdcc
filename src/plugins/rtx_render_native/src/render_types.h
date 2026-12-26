#pragma once
#include <QSize>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <vector>
#include <pxr/usd/sdf/path.h>

namespace usdcc::rtx {
enum class Mode {
    RealTime,
    PathTracing,
    Minimal
};
struct Camera {
    std::array<double, 16> matrix{};
    float horizontal = 10, vertical = 10;
    float nearClip = .1f, farClip = 10000;
    bool orthographic = false;
    bool operator==(const Camera&) const = default;
};
// Match Storm light intensities (docs/in-progress/RTX_LIGHT_INTENSITY.md §4). On, the private
// camera gets unit exposure with `multiplier` as its responsivity; off, it gets none and ovrtx
// uses its own camera defaults (about 1/1134).
struct LightMatch {
    bool on = false;
    double multiplier = 1.0;
    bool operator==(const LightMatch&) const = default;
};
// What light matching did to the materials' emission (stage_bridge.h, scaleEmission()): the
// emissive values it scaled, and those it couldn't (a texture or an interface input that
// feeds something else too, or a connection it doesn't know).
struct EmissionScaling {
    std::vector<PXR_NS::SdfPath> scaled;
    std::vector<PXR_NS::SdfPath> skipped;
};
// An attribute's value as the renderer is given it, without a new snapshot (Engine::update()):
// a number, or a vector of them, in the order and size the attribute has.
struct AttributeValue {
    enum class Kind {
        Float,
        Int,
        UInt
    };
    Kind kind = Kind::Float;
    int bits = 32;
    std::vector<int64_t> shape;  // {1} for one number, {1, n} for a vector of n
    std::vector<unsigned char> bytes;
    bool operator==(const AttributeValue&) const = default;
};
// By prim path, then attribute name.
using AttributeEdits = std::map<std::pair<QString, QString>, AttributeValue>;
struct Snapshot {
    QString file, product, camera;
    std::shared_ptr<QTemporaryDir> folder;
    Camera view;
    QSize size;
    Mode mode = Mode::RealTime;
    LightMatch light;
    // The RenderVar shown: HdrColor (linear, through usdcc's view transform) or, with
    // RTX Tonemap, LdrColor (ovrtx's own tonemap, docs/done/COLOR_MANAGEMENT.md §5).
    QString colorVar = QStringLiteral("HdrColor");
    bool geometryKnown = false;
    std::set<QString> geometry;
    // With light matching, docs/in-progress/RTX_LIGHT_INTENSITY.md §2.6.
    EmissionScaling emission;
    // MDL modules named by a bare path that usdcc's search folders don't have: ovrtx finds
    // them only in its own library (docs/done/MATERIAL_EDITOR.md §3.5, milestone B).
    std::vector<std::string> missingMdl;
};
struct Request {
    uint64_t generation = 0;
    uint64_t revision = 0;
    uint64_t selectionRevision = 1;
    QStringList selection;
    std::shared_ptr<Snapshot> snapshot;
    Camera camera;
    QSize size;
    Mode mode = Mode::RealTime;
    int budget = 128;
    std::map<QString, std::array<double, 16>> transforms;
    AttributeEdits values;
};
// Each client has one desired state. Replacing it coalesces camera, resize and
// edit work; generations prevent old scene writes and results crossing reloads.
struct Schedule {
    Request desired;
    bool active = false, visible = true, closed = false;
    void replace(std::shared_ptr<Snapshot> scene, int budget) {
        ++desired.generation;
        ++desired.revision;
        desired.snapshot = std::move(scene);
        desired.camera = desired.snapshot->view;
        desired.size = desired.snapshot->size;
        desired.mode = desired.snapshot->mode;
        desired.budget = budget;
        desired.transforms.clear();
        desired.values.clear();
    }
    bool accepts(uint64_t generation, uint64_t revision) const {
        return !closed && active && visible && desired.generation == generation && desired.revision == revision;
    }
    bool acceptsFrame(uint64_t generation, uint64_t revision, uint64_t selectionRevision) const {
        return accepts(generation, revision) && desired.selectionRevision == selectionRevision;
    }
};
inline int sampleBudget(int frame, int target) { return std::min(target, int(uint32_t(1) << std::min(frame, 30))); }
}  // namespace usdcc::rtx
