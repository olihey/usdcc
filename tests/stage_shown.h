#pragma once

// What a stage shows, as text: for a test that says two stages show the same.

#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/editContext.h>
#include <pxr/usd/usd/primRange.h>
#include <pxr/usd/usd/relationship.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usd/variantSets.h>

#include <QFile>
#include <QString>

#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace usdcc::test {

inline bool writeFile(const QString& path, const char* text) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(text) >= 0;
}

// Everything the prim at `path` and those below it show: types, values and targets. Asset
// paths by their file names, as a flattened layer writes them in full.
inline std::string shown(const PXR_NS::UsdStageRefPtr& stage, const char* path) {
    std::ostringstream out;
    const PXR_NS::UsdPrim root = stage->GetPrimAtPath(PXR_NS::SdfPath(path));
    if (!root) return "none";
    for (const PXR_NS::UsdPrim& prim : PXR_NS::UsdPrimRange(root, PXR_NS::UsdPrimAllPrimsPredicate)) {
        out << prim.GetPath() << " " << prim.GetTypeName() << " " << prim.GetSpecifier() << " active=" << prim.IsActive() << "\n";
        for (const PXR_NS::UsdProperty& property : prim.GetProperties()) {
            out << "  " << property.GetName();
            if (const PXR_NS::UsdAttribute attribute = property.As<PXR_NS::UsdAttribute>()) {
                PXR_NS::VtValue value;
                attribute.Get(&value);
                if (value.IsHolding<PXR_NS::SdfAssetPath>()) {
                    const std::string file = value.UncheckedGet<PXR_NS::SdfAssetPath>().GetAssetPath();
                    out << " " << attribute.GetTypeName() << " = @" << file.substr(file.find_last_of('/') + 1) << "@";
                } else {
                    out << " " << attribute.GetTypeName() << " = " << value;
                }
                std::vector<double> times;
                attribute.GetTimeSamples(&times);
                for (const double time : times) {
                    attribute.Get(&value, time);
                    out << " [" << time << ": " << value << "]";
                }
            } else if (const PXR_NS::UsdRelationship relationship = property.As<PXR_NS::UsdRelationship>()) {
                PXR_NS::SdfPathVector targets;
                relationship.GetTargets(&targets);
                for (const PXR_NS::SdfPath& target : targets) out << " -> " << target;
            }
            out << "\n";
        }
    }
    return out.str();
}

inline void select(const PXR_NS::UsdStageRefPtr& stage, const char* path, const std::map<std::string, std::string>& selections) {
    const PXR_NS::UsdPrim prim = stage->GetPrimAtPath(PXR_NS::SdfPath(path));
    const PXR_NS::UsdEditContext session(stage, stage->GetSessionLayer());
    for (const auto& [set, variant] : selections) prim.GetVariantSet(set).SetVariantSelection(variant);
}

}  // namespace usdcc::test
