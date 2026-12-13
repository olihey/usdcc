#include "usdcc/usd/viewport_visualizers.h"

#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/boundable.h>

#include <QTimer>

#include <algorithm>
#include <functional>
#include <optional>
#include <set>
#include <utility>

namespace usdcc::usd {

using namespace PXR_NS;

namespace {
// Edits, scrubbing and selection changes come in bursts: one build for each burst.
constexpr int kSettleMs = 30;

// What one visualization asks the worker for.
struct Job {
    VisualizedLines head;  // the visualization, its label and color, and problems found while reading
    std::function<void(const VisualizerInput&, VisualizerOutput&)> build;
    std::vector<VisualizerInput> inputs;
};

void collect(VisualizedLines& lines, const VisualizerInput& input, const VisualizerOutput& output) {
    ++lines.prims;
    lines.elements += output.elements;
    lines.stride = std::max(lines.stride, output.stride);
    lines.flipped += output.flipped;
    if (!output.problem.empty()) lines.problems.push_back(input.prim.GetString() + ": " + output.problem);
    lines.lines.insert(lines.lines.end(), output.lines.begin(), output.lines.end());
}

std::shared_ptr<const std::vector<VisualizedLines>> runJobs(const std::vector<Job>& jobs) {
    auto result = std::make_shared<std::vector<VisualizedLines>>();
    result->reserve(jobs.size());
    for (const Job& job : jobs) {
        VisualizedLines lines = job.head;
        for (const VisualizerInput& input : job.inputs) {
            VisualizerOutput output;
            if (job.build) job.build(input, output);
            collect(lines, input, output);
        }
        result->push_back(std::move(lines));
    }
    return result;
}
}  // namespace

ViewportVisualizers::ViewportVisualizers(QObject* parent)
    : QObject(parent), m_lines(std::make_shared<const std::vector<VisualizedLines>>()) {
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    m_timer->setInterval(kSettleMs);
    connect(m_timer, &QTimer::timeout, this, &ViewportVisualizers::build);
}

void ViewportVisualizers::setVisualizations(const PrimvarVisualizations& visualizations) {
    if (visualizations == m_visualizations) return;
    m_visualizations = visualizations;
    schedule();
}

void ViewportVisualizers::setStage(const UsdStageRefPtr& stage) {
    if (stage == m_stage) return;
    m_stage = stage;
    schedule();
}

void ViewportVisualizers::setTime(UsdTimeCode time) {
    if (time == m_time) return;
    m_time = time;
    if (m_visualizations.active()) schedule();
}

void ViewportVisualizers::setSelection(const std::vector<SdfPath>& selection) {
    if (selection == m_selection) return;
    m_selection = selection;
    if (m_visualizations.active() && !m_visualizations.allPrims) schedule();
}

void ViewportVisualizers::refresh() {
    if (m_visualizations.active()) schedule();
}

void ViewportVisualizers::schedule() {
    m_building = true;
    if (!m_timer->isActive()) m_timer->start();
}

std::vector<UsdPrim> ViewportVisualizers::primsFor(const UsdStageRefPtr& stage, const std::vector<SdfPath>& selection, bool allPrims) {
    std::vector<UsdPrim> prims;
    if (!stage) return prims;
    std::set<SdfPath> seen;
    const auto walk = [&](const UsdPrim& root) {
        for (const UsdPrim& prim : UsdPrimRange(root, UsdTraverseInstanceProxies())) {
            if (prims.size() >= kMaxPrims) return;
            if (!prim.IsA<UsdGeomBoundable>() || !seen.insert(prim.GetPath()).second) continue;
            prims.push_back(prim);
        }
    };
    if (allPrims) {
        walk(stage->GetPseudoRoot());
        return prims;
    }
    for (const SdfPath& path : selection) {
        if (const UsdPrim prim = stage->GetPrimAtPath(path.GetPrimPath())) walk(prim);
    }
    return prims;
}

PrimvarVisualizations ViewportVisualizers::toggled(PrimvarVisualizations visualizations, const std::string& subject,
                                                   const std::string& visualizer, bool on, const UsdStageRefPtr& stage,
                                                   const std::vector<SdfPath>& selection, UsdTimeCode time) {
    std::vector<PrimvarVisualization>& shown = visualizations.shown;
    const auto same = [&](const PrimvarVisualization& v) { return v.subject == subject && (visualizer.empty() || v.visualizer == visualizer); };
    if (!on) {
        std::erase_if(shown, same);
        return visualizations;
    }
    if (visualizer.empty() || std::any_of(shown.begin(), shown.end(), same)) return visualizations;
    PrimvarVisualization added;
    added.subject = subject;
    added.visualizer = visualizer;
    if (!shown.empty()) {
        added.options = shown.front().options;
    } else {
        added.options.length = defaultVisualizerLength(primsFor(stage, selection, visualizations.allPrims), time);
    }
    shown.push_back(std::move(added));
    return visualizations;
}

void ViewportVisualizers::build() {
    if (!m_visualizations.active() || !m_stage) {
        m_latest.drop();
        m_building = false;
        if (!m_lines->empty()) {
            m_lines = std::make_shared<const std::vector<VisualizedLines>>();
            Q_EMIT linesChanged();
        }
        return;
    }
    const std::vector<UsdPrim> prims = primsFor(m_stage, m_selection, m_visualizations.allPrims);
    // Each prim's subjects, read once for all the visualizations.
    std::vector<std::vector<VisualizerSubject>> subjects;
    subjects.reserve(prims.size());
    for (const UsdPrim& prim : prims) subjects.push_back(visualizerSubjects(prim));

    std::vector<Job> jobs;
    std::size_t inputs = 0;
    for (const PrimvarVisualization& visualization : m_visualizations.shown) {
        Job job;
        job.head.visualization = visualization;
        const PrimvarVisualizer* visualizer = PrimvarVisualizers::instance().find(visualization.visualizer);
        if (!visualizer) {
            job.head.label = visualization.visualizer;
            job.head.problems.push_back("No visualizer " + visualization.visualizer + " is installed.");
            jobs.push_back(std::move(job));
            continue;
        }
        job.head.label = visualizer->label;
        job.head.color = visualizer->color;
        job.build = visualizer->build;
        for (std::size_t i = 0; i < prims.size(); ++i) {
            const auto subject = std::find_if(subjects[i].begin(), subjects[i].end(),
                                              [&visualization](const VisualizerSubject& s) { return s.name == visualization.subject; });
            if (subject == subjects[i].end()) continue;
            const TfType primType = prims[i].GetPrimTypeInfo().GetSchemaType();
            if (!visualizerMatch(*visualizer, primType, *subject) || (visualizer->applies && !visualizer->applies(prims[i], *subject))) continue;
            VisualizerInput input;
            if (!readVisualizerInput(prims[i], *subject, m_time, input, visualizer->alsoReads)) continue;
            input.options = visualization.options;
            job.inputs.push_back(std::move(input));
        }
        inputs += job.inputs.size();
        jobs.push_back(std::move(job));
    }
    // The budget shared between every prim of every visualization.
    const std::size_t each = std::max<std::size_t>(1, kMaxLines / std::max<std::size_t>(1, inputs));
    for (Job& job : jobs) {
        for (VisualizerInput& input : job.inputs) input.maxLines = each;
    }
    // Those that build on the main thread do it now, and hand the worker what they made.
    for (Job& job : jobs) {
        const PrimvarVisualizer* visualizer = PrimvarVisualizers::instance().find(job.head.visualization.visualizer);
        if (!visualizer || job.build || !visualizer->buildOnMainThread) continue;
        // A copy: what it runs may change the visualizers.
        const auto buildHere = visualizer->buildOnMainThread;
        for (const VisualizerInput& input : job.inputs) {
            VisualizerOutput output;
            buildHere(m_stage->GetPrimAtPath(input.prim), m_time, input, output);
            collect(job.head, input, output);
        }
        job.inputs.clear();
    }

    m_building = true;
    usdcc::core::runOnWorker(
        this, {.category = "usdcc.viewport", .what = "Drawing primvar visualizations", .ticket = m_latest.next()},
        [jobs = std::move(jobs)]() { return runJobs(jobs); },
        [this](std::optional<std::shared_ptr<const std::vector<VisualizedLines>>> result) {
            m_building = false;
            if (result && *result) m_lines = std::move(*result);
            Q_EMIT linesChanged();
        });
}

}  // namespace usdcc::usd
