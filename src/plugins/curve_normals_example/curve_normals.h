// A primvar visualizer for the normals of basis curves (docs/done/PRIMVAR_VISUALIZERS.md §8). Apart
// from the plugin's entry points, so the tests can build it too.
#pragma once

#include "usdcc/usd/primvar_visualizers.h"

namespace curve_normals {

inline constexpr const char* kId = "org.usdcc.curve-normals-example.normals";

// What the plugin registers: "Curve Normals as Lines", for the normals of BasisCurves.
usdcc::usd::PrimvarVisualizer curveNormalsVisualizer();

// Its lines for one prim: a normal at each point for vertex or varying interpolation, one at the
// middle point of each curve for uniform, and the same one there for constant.
void buildCurveNormals(const usdcc::usd::VisualizerInput& input, usdcc::usd::VisualizerOutput& output);

}  // namespace curve_normals
