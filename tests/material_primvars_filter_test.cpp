// The viewport's filter that has Storm read a prim's primvars again once its material may read
// others (material_primvars_filter.h): behind the pruning it is for, scene materials off and on
// again, and behind UsdImaging's scene of a stage whose material is edited. What Storm then draws
// needs a GPU: tests/viewport_material_primvars_check.py. Runs in usdcc_tests.
#include "test_harness.h"

#include "../src/cpp/usd/src/fixed_data_sources.h"
#include "../src/cpp/usd/src/material_primvars_filter.h"

#include <pxr/imaging/hd/materialBindingsSchema.h>
#include <pxr/imaging/hd/primvarsSchema.h>
#include <pxr/imaging/hd/retainedSceneIndex.h>
#include <pxr/imaging/hd/sceneIndexObserver.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hd/xformSchema.h>
#include <pxr/imaging/hdsi/sceneMaterialPruningSceneIndex.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdShade/material.h>
#include <pxr/usd/usdShade/materialBindingAPI.h>
#include <pxr/usd/usdShade/shader.h>
#include <pxr/usdImaging/usdImaging/sceneIndices.h>
#include <pxr/usdImaging/usdImaging/stageSceneIndex.h>

#include <map>
#include <string>

PXR_NAMESPACE_USING_DIRECTIVE
using namespace usdcc::usd;

namespace {
// What an observer is told since it was last cleared.
struct Notices : HdSceneIndexObserver {
    std::map<SdfPath, HdDataSourceLocatorSet> dirtied;
    std::map<SdfPath, TfToken> added;
    std::size_t removed = 0;
    void PrimsAdded(const HdSceneIndexBase&, const AddedPrimEntries& entries) override {
        for (const AddedPrimEntry& entry : entries) added[entry.primPath] = entry.primType;
    }
    void PrimsRemoved(const HdSceneIndexBase&, const RemovedPrimEntries& entries) override { removed += entries.size(); }
    void PrimsDirtied(const HdSceneIndexBase&, const DirtiedPrimEntries& entries) override {
        for (const DirtiedPrimEntry& entry : entries) dirtied[entry.primPath].insert(entry.dirtyLocators);
    }
    void PrimsRenamed(const HdSceneIndexBase&, const RenamedPrimEntries&) override {}

    bool has(const char* path, const HdDataSourceLocator& locator) const {
        const auto it = dirtied.find(SdfPath(path));
        return it != dirtied.end() && it->second.Contains(locator);
    }
    void clear() {
        dirtied.clear();
        added.clear();
        removed = 0;
    }
};
}  // namespace

USDCC_TEST(material_pruning_dirties_primvars) {
    const HdDataSourceLocator& bindings = HdMaterialBindingsSchema::GetDefaultLocator();
    const HdDataSourceLocator& primvars = HdPrimvarsSchema::GetDefaultLocator();
    const HdContainerDataSourceHandle bound = hd::FixedContainerDataSource::New(hd::FixedContainerDataSource::Children{
        {HdMaterialBindingsSchema::GetSchemaToken(), hd::FixedContainerDataSource::New()}});

    const HdRetainedSceneIndexRefPtr input = HdRetainedSceneIndex::New();
    input->AddPrims({{SdfPath("/Curves"), HdPrimTypeTokens->basisCurves, bound},
                     {SdfPath("/Points"), HdPrimTypeTokens->points, bound},
                     {SdfPath("/Plain"), HdPrimTypeTokens->basisCurves, hd::FixedContainerDataSource::New()},
                     {SdfPath("/Look"), HdPrimTypeTokens->material, hd::FixedContainerDataSource::New()}});
    const HdsiSceneMaterialPruningSceneIndexRefPtr pruning = HdsiSceneMaterialPruningSceneIndex::New(input);
    const MaterialPrimvarsSceneIndex::RefPtr filter = MaterialPrimvarsSceneIndex::New(pruning);
    Notices notices;
    filter->AddObserver(HdSceneIndexObserverPtr(&notices));

    for (const bool pruned : {true, false}) {
        notices.clear();
        pruning->SetEnabled(pruned);
        const char* when = pruned ? "materials off" : "materials on again";
        for (const char* path : {"/Curves", "/Points"}) {
            CHECK(notices.has(path, bindings) && notices.has(path, primvars), "%s: the primvars of %s are dirty with its bindings", when, path);
        }
        CHECK(!notices.dirtied.contains(SdfPath("/Plain")), "%s: curves without a material aren't touched", when);
        CHECK(notices.added.contains(SdfPath("/Look")) && notices.added[SdfPath("/Look")].IsEmpty() == pruned,
              "%s: the material's own notice goes through", when);
        CHECK(filter->GetPrim(SdfPath("/Look")).primType.IsEmpty() == pruned, "%s: and the prim is the input's", when);
    }

    // Anything else is passed on as it came.
    notices.clear();
    input->DirtyPrims({{SdfPath("/Curves"), HdDataSourceLocatorSet{HdXformSchema::GetDefaultLocator()}},
                       {SdfPath("/Points"), HdDataSourceLocatorSet{bindings}}});
    CHECK(notices.has("/Curves", HdXformSchema::GetDefaultLocator()) && !notices.has("/Curves", primvars), "a moved prim's primvars stay clean");
    CHECK(notices.has("/Points", primvars), "beside one bound to another material");
    notices.clear();
    input->DirtyPrims({{SdfPath("/Curves"), HdDataSourceLocatorSet{HdXformSchema::GetDefaultLocator()}}});
    CHECK(notices.has("/Curves", HdXformSchema::GetDefaultLocator()) && !notices.has("/Curves", primvars), "and on its own");
    input->RemovePrims({SdfPath("/Points")});
    CHECK(notices.removed == 1 && filter->GetChildPrimPaths(SdfPath::AbsoluteRootPath()).size() == 3, "follows what goes");
    filter->RemoveObserver(HdSceneIndexObserverPtr(&notices));
}

USDCC_TEST(material_edit_dirties_primvars) {
    const SdfLayerRefPtr layer = SdfLayer::CreateAnonymous("edit.usda");
    CHECK(layer->ImportFromString(R"(#usda 1.0
def Material "Look"
{
    token outputs:mtlx:surface.connect = </Look/Surface.outputs:out>
    def Shader "Amount"
    {
        uniform token info:id = "ND_geompropvalue_float"
        string inputs:geomprop = "amount"
        float outputs:out
    }
    def Shader "Surface"
    {
        uniform token info:id = "ND_standard_surface_surfaceshader"
        float inputs:base = 0.5
        float inputs:emission.connect = </Look/Amount.outputs:out>
        token outputs:out
    }
}
def Material "Other"
{
}
def BasisCurves "Curves" (prepend apiSchemas = ["MaterialBindingAPI"])
{
    rel material:binding = </Look>
}
def Mesh "Parts"
{
    int[] faceVertexCounts = [3]
    int[] faceVertexIndices = [0, 1, 2]
    point3f[] points = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]
    def GeomSubset "Part" (prepend apiSchemas = ["MaterialBindingAPI"])
    {
        uniform token elementType = "face"
        int[] indices = [0]
        rel material:binding = </Look>
    }
}
)"),
          "the stage's text");
    const UsdStageRefPtr stage = UsdStage::Open(layer);
    UsdImagingCreateSceneIndicesInfo info;
    info.stage = stage;
    const UsdImagingSceneIndices indices = UsdImagingCreateSceneIndices(info);
    const MaterialPrimvarsSceneIndex::RefPtr filter = MaterialPrimvarsSceneIndex::New(indices.finalSceneIndex);
    Notices notices;
    filter->AddObserver(HdSceneIndexObserverPtr(&notices));
    const auto edited = [&](const auto& edit) {
        notices.clear();
        edit();
        indices.stageSceneIndex->ApplyPendingUpdates();
    };
    const HdDataSourceLocator& primvars = HdPrimvarsSchema::GetDefaultLocator();
    const UsdShadeShader surface(stage->GetPrimAtPath(SdfPath("/Look/Surface")));
    const UsdShadeShader amount(stage->GetPrimAtPath(SdfPath("/Look/Amount")));

    edited([&] { surface.GetInput(TfToken("base")).Set(0.6f); });
    CHECK(notices.has("/Look", primvars) && notices.has("/Parts", primvars), "the first edit: what the material read before isn't known");
    for (const float base : {0.7f, 0.8f}) {
        edited([&] { surface.GetInput(TfToken("base")).Set(base); });
        CHECK(notices.dirtied.contains(SdfPath("/Look")) && !notices.has("/Look", primvars) && !notices.has("/Parts", primvars),
              "a number (%g): the material changes, no primvar is read again", base);
    }

    edited([&] { amount.GetInput(TfToken("geomprop")).Set(std::string("other")); });
    CHECK(notices.has("/Look", primvars), "another primvar's name: Storm dirties what is bound to it");
    CHECK(notices.has("/Parts", primvars), "and the mesh of a GeomSubset it is bound to");
    edited([&] { surface.GetInput(TfToken("emission")).ClearSources(); });
    CHECK(notices.has("/Look", primvars) && notices.has("/Parts", primvars), "a connection gone");

    const UsdShadeMaterial other(stage->GetPrimAtPath(SdfPath("/Other")));
    edited([&] { UsdShadeMaterialBindingAPI(stage->GetPrimAtPath(SdfPath("/Parts/Part"))).Bind(other); });
    CHECK(notices.has("/Parts", primvars), "another material on the GeomSubset");
    edited([&] { amount.GetInput(TfToken("geomprop")).Set(std::string("amount")); });
    edited([&] { surface.GetInput(TfToken("emission")).ConnectToSource(amount.GetOutput(TfToken("out"))); });
    CHECK(notices.has("/Look", primvars) && !notices.has("/Parts", primvars), "no longer the mesh's material");

    // Followed as they come and go.
    edited([&] {
        const UsdPrim added = stage->DefinePrim(SdfPath("/Parts/More"), TfToken("GeomSubset"));
        UsdShadeMaterialBindingAPI::Apply(added).Bind(UsdShadeMaterial(stage->GetPrimAtPath(SdfPath("/Look"))));
    });
    edited([&] { amount.GetInput(TfToken("geomprop")).Set(std::string("other")); });
    CHECK(notices.has("/Parts", primvars), "a GeomSubset made since");
    edited([&] { stage->RemovePrim(SdfPath("/Parts/More")); });
    edited([&] { amount.GetInput(TfToken("geomprop")).Set(std::string("amount")); });
    CHECK(notices.has("/Look", primvars) && !notices.has("/Parts", primvars), "and one that is gone");
    filter->RemoveObserver(HdSceneIndexObserverPtr(&notices));
}
