#pragma once

// A viewport's primvar visualizations made into lines (docs/done/PRIMVAR_VISUALIZERS.md §5): the
// prims' data read on the main thread, the lines built on a worker, the last ones kept for each
// frame until newer ones are ready. Only the latest request's answer is kept.

#include "usdcc/core/export.h"
#include "usdcc/core/worker.h"
#include "usdcc/usd/primvar_visualizers.h"

#include <pxr/base/gf/vec4f.h>
#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/common.h>
#include <pxr/usd/usd/timeCode.h>

#include <QObject>

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

class QTimer;

namespace usdcc::usd {

// What one visualization drew, over every prim it's on.
struct VisualizedLines {
    PrimvarVisualization visualization;
    std::string label;  // the visualizer's
    PXR_NS::GfVec4f color{1.0f, 1.0f, 1.0f, 1.0f};
    std::vector<VisualizerLine> lines;
    std::size_t prims = 0;     // that it was drawn on
    std::size_t elements = 0;  // that it could have drawn
    std::size_t stride = 1;    // the largest of its prims'
    std::size_t flipped = 0;
    std::vector<std::string> problems;  // "/World/Quad: 5 normals for 6 face corners."
};

class USDCC_USD_UI_API ViewportVisualizers : public QObject {
    Q_OBJECT

public:
    // At most this many prims are read for one visualization, and this many lines drawn for
    // all of them together.
    static constexpr std::size_t kMaxPrims = 1000;
    static constexpr std::size_t kMaxLines = 250000;

    explicit ViewportVisualizers(QObject* parent = nullptr);

    void setVisualizations(const PrimvarVisualizations& visualizations);
    const PrimvarVisualizations& visualizations() const { return m_visualizations; }
    // What they're drawn for. Each change asks for new lines, shortly after.
    void setStage(const PXR_NS::UsdStageRefPtr& stage);
    void setTime(PXR_NS::UsdTimeCode time);
    void setSelection(const std::vector<PXR_NS::SdfPath>& selection);
    // The stage changed: new lines, shortly after.
    void refresh();

    // The latest lines, one entry for each visualization: empty until the first are built.
    const std::vector<VisualizedLines>& lines() const { return *m_lines; }
    // Lines were asked for and aren't back yet: for tests.
    bool isBuilding() const { return m_building; }

    // The prims a visualization of `visualizations` is drawn on: the selected ones and those under
    // them, or every prim of the stage; imageable ones only, at most kMaxPrims.
    static std::vector<PXR_NS::UsdPrim> primsFor(const PXR_NS::UsdStageRefPtr& stage, const std::vector<PXR_NS::SdfPath>& selection,
                                                 bool allPrims);
    // `visualizations` with `subject` drawn by `visualizer` added (`on`) or taken away. One added
    // takes the options of those already there, or for the first a length from
    // defaultVisualizerLength() of the prims it would be drawn on. An empty `visualizer` with
    // `on` false takes away every visualization of `subject`.
    static PrimvarVisualizations toggled(PrimvarVisualizations visualizations, const std::string& subject,
                                         const std::string& visualizer, bool on, const PXR_NS::UsdStageRefPtr& stage,
                                         const std::vector<PXR_NS::SdfPath>& selection, PXR_NS::UsdTimeCode time);

Q_SIGNALS:
    // New lines are in lines(): draw again.
    void linesChanged();

private:
    void schedule();
    void build();

    PrimvarVisualizations m_visualizations;
    PXR_NS::UsdStageRefPtr m_stage;
    PXR_NS::UsdTimeCode m_time = PXR_NS::UsdTimeCode::Default();
    std::vector<PXR_NS::SdfPath> m_selection;
    std::shared_ptr<const std::vector<VisualizedLines>> m_lines;
    QTimer* m_timer = nullptr;
    usdcc::core::Latest m_latest;
    bool m_building = false;
};

}  // namespace usdcc::usd
