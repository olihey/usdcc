// An example C++ plugin (docs/done/PRIMVAR_VISUALIZERS.md §8): viewports draw the normals of basis
// curves as lines. The visualizer itself is in curve_normals.cpp.
#include "curve_normals.h"

#include "usdcc/plugin/plugin.h"

USDCC_PLUGIN_EXPORT void usdcc_plugin_activate(usdcc::plugin::Host& host) {
    host.addPrimvarVisualizer(curve_normals::curveNormalsVisualizer());
}

USDCC_PLUGIN_EXPORT void usdcc_plugin_deactivate(usdcc::plugin::Host&) {
    usdcc::usd::PrimvarVisualizers::instance().remove(curve_normals::kId);
}
