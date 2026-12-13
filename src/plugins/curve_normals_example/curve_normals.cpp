#include "curve_normals.h"

#include <pxr/base/gf/vec3d.h>
#include <pxr/base/tf/type.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/usdGeom/basisCurves.h>
#include <pxr/usd/usdGeom/tokens.h>

#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

namespace curve_normals {

using namespace usdcc::usd;

namespace {

const PXR_NS::GfVec4f kColor(0.45f, 0.9f, 0.55f, 1.0f);

}  // namespace

PrimvarVisualizer curveNormalsVisualizer() {
    PrimvarVisualizer visualizer;
    visualizer.id = kId;
    visualizer.label = "Curve Normals as Lines";
    // The fields say what it can draw; the Visualize menu offers it only where they match.
    visualizer.primTypes = {PXR_NS::TfType::Find<PXR_NS::UsdGeomBasisCurves>()};
    visualizer.names = {"normals"};
    visualizer.roles = {PXR_NS::SdfValueRoleNames->Normal};
    visualizer.types = {PXR_NS::SdfValueTypeNames->Float3, PXR_NS::SdfValueTypeNames->Double3, PXR_NS::SdfValueTypeNames->Half3};
    visualizer.interpolations = {PXR_NS::UsdGeomTokens->vertex, PXR_NS::UsdGeomTokens->varying, PXR_NS::UsdGeomTokens->uniform,
                                 PXR_NS::UsdGeomTokens->constant};
    visualizer.build = buildCurveNormals;
    visualizer.color = kColor;
    return visualizer;
}

void buildCurveNormals(const VisualizerInput& input, VisualizerOutput& output) {
    // `build` runs on a worker: it reads only `input`, which owns its data.
    output = VisualizerOutput();
    if (input.options.length <= 0.0) {
        output.problem = "The visualization has no length.";
        return;
    }
    if (input.subject.elementSize != 1) {
        output.problem = "Normals with an element size other than 1 can't be drawn.";
        return;
    }
    const PXR_NS::VtVec3fArray& points = input.points;
    if (points.empty()) {
        output.problem = "The curves have no points.";
        return;
    }
    const std::vector<PXR_NS::GfVec3f> normals = visualizerVectors(input.values);
    if (normals.empty()) {
        output.problem = "The values aren't vectors of three numbers.";
        return;
    }
    const PXR_NS::TfToken& interpolation = input.subject.interpolation;

    if (interpolation == PXR_NS::UsdGeomTokens->vertex || interpolation == PXR_NS::UsdGeomTokens->varying) {
        // Varying normals of cubic curves are fewer than the points; this example leaves them out.
        if (normals.size() != points.size()) {
            output.problem = std::to_string(normals.size()) + " normals for " + std::to_string(points.size()) + " points.";
            return;
        }
        // planVisualizerLines() keeps to the line budget: draw every stride-th element.
        const std::size_t stride = planVisualizerLines(points.size(), input.maxLines, output);
        for (std::size_t point = 0; point < points.size(); point += stride) {
            addVisualizerLine(input, PXR_NS::GfVec3d(points[point]), PXR_NS::GfVec3d(normals[point]), VisualizerDirection::Normal, kColor, output);
        }
        return;
    }

    // Uniform and constant: one line a curve, from its middle point.
    const PXR_NS::VtIntArray& counts = input.curveVertexCounts;
    const bool constant = interpolation == PXR_NS::UsdGeomTokens->constant;
    if (!constant && normals.size() != counts.size()) {
        output.problem = std::to_string(normals.size()) + " normals for " + std::to_string(counts.size()) + " curves.";
        return;
    }
    const std::size_t stride = planVisualizerLines(counts.size(), input.maxLines, output);
    std::size_t start = 0;
    for (std::size_t curve = 0; curve < counts.size(); ++curve) {
        const std::size_t count = std::size_t(std::max(counts[curve], 0));
        if (curve % stride == 0 && count > 0 && start + count <= points.size()) {
            const PXR_NS::GfVec3d anchor(points[start + count / 2]);
            addVisualizerLine(input, anchor, PXR_NS::GfVec3d(normals[constant ? 0 : curve]), VisualizerDirection::Normal, kColor, output);
        }
        start += count;
    }
}

}  // namespace curve_normals
