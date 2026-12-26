#pragma once

#include <pybind11/pybind11.h>

namespace usdcc::usd::python {

// Binds usdcc::usd::StageManager into `m`. Shared by the standalone module
// (usdcc/_usd.pyd) and the app's embedded module (_usdcc_app), so
// usdcc.usd's API is the same in a plain python and inside the app
// (docs/done/SCRIPTING.md §4.1).
//
// StageManager's stages cross by id: every stage it opens is in
// UsdUtilsStageCache::Get(), only its integer cache id crosses, and Python
// gets the real stage through OpenUSD's own bindings:
//   UsdUtils.StageCache.Get().Find(Usd.StageCache.Id.FromLongInt(id))
// (usdcc/usd.py does that). Prim paths cross as strings. There is no pybind11
// type_caster for any pxr type: one for UsdStageRefPtr was tried in M2 and
// pxr's own argument matching broke afterwards (docs/PLAN.md open question 11).
//
// Functions that take any Usd.Stage, not only an open one (validation_check,
// the primvar_* ones), take a py::object and unwrap it with
// pxr_boost::python::extract<UsdStagePtr>; bind_assets.cpp makes a
// pxr_boost::python class of its own. Both are explicit calls into pxr's
// bindings, not a caster, and tests/python_bindings_test.cpp checks pxr's
// argument matching still works after them.
void bindStageManager(pybind11::module_& m);
// Part of it: usdcc.assets' (bind_assets.cpp).
void bindAssets(pybind11::module_& m);
// And usdcc.primvars' (bind_primvars.cpp).
void bindPrimvars(pybind11::module_& m);
// And usdcc.assets' asset path commands (bind_asset_path_actions.cpp).
void bindAssetPathActions(pybind11::module_& m);
// Takes out the asset path commands Python added, whose callables are Python's: before an
// interpreter ends (the app's, at the end of its scripting; a plain one's at exit, on its own).
void removeScriptedAssetPathActions();
// The same for the versionings Python registered (usdcc.assets.register_versioning()).
void removeScriptedVersionings();

}  // namespace usdcc::usd::python
