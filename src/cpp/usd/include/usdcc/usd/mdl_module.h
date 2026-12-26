#pragma once

#include <pxr/pxr.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/valueTypeName.h>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace usdcc::usd {

// What the Material Editor needs of an MDL module: its exported materials' and functions'
// signatures, their annotations, and the enums and structs their parameters use
// (docs/done/MATERIAL_EDITOR.md §3.5). A text parser, not a compiler: it reads declarations
// and skips bodies, so it can't tell a module is broken (the renderer says so), it keeps a
// default only when it's a literal, and it doesn't read .mdle. Qt-free.

struct MdlParameter {
    std::string name;
    std::string mdlType;              // as written, without uniform/varying: "color", "::base::texture_return"
    PXR_NS::SdfValueTypeName usdType; // MDL's types to USD's (§3.5); a struct or material is token
    PXR_NS::VtValue defaultValue;     // empty where the default isn't a literal
    std::string label;                // anno::display_name
    std::string page;                 // anno::in_group, nested with ":"
    std::string help;                 // anno::description
    std::optional<std::pair<double, double>> hardRange;
    std::optional<std::pair<double, double>> softRange;
    std::optional<int> uiOrder;
    bool hidden = false;              // anno::hidden or anno::unused: no port
    bool uniform = false;
    std::vector<std::pair<std::string, int>> enumOptions;  // for an enum: its values
};

struct MdlDefinition {
    std::string name;                 // "OmniPBR"
    std::string subIdentifier;        // the name, or with its parameter types where it's overloaded: "f(float,int)"
    bool isMaterial = false;
    std::string returnType;           // "material", "float3", "::base::texture_return"
    PXR_NS::SdfValueTypeName outputType;  // outputs:out's: token for a material or a struct
    std::vector<MdlParameter> params; // in ui_order, then as written; hidden ones included and marked
    std::string label;
    std::string help;
    bool hidden = false;
    std::string presetOf;             // a "(*)" preset's base material, qualified as written
};

struct MdlEnum {
    std::string name;
    std::vector<std::pair<std::string, int>> values;
};

struct MdlModule {
    std::string qualifiedName;        // "::OmniSurface::OmniImage"
    std::string file;
    // Modules it imports, qualified, with the name it imports from each ("*" for all).
    std::vector<std::pair<std::string, std::string>> imports;
    std::vector<MdlEnum> enums;
    std::vector<std::string> structs;
    std::vector<MdlDefinition> definitions;
    std::vector<std::string> errors;  // what it couldn't read; the rest is still there
    bool read = false;                // false if the file couldn't be opened

    const MdlDefinition* definition(const std::string& subIdentifier) const;
};

// Gives a parsed module by its qualified name ("::OmniSurface::OmniImage"), or null where
// it can't be found. How enums and "(*)" presets from other modules are followed.
using MdlModuleResolver = std::function<const MdlModule*(const std::string& qualifiedName)>;

// The module's qualified name from a file under a search root: <root>/a/b.mdl is "::a::b".
// Empty if the file isn't under it.
std::string mdlModuleNameFor(const std::string& file, const std::string& root);

// Reads a module from its text. `resolve` may be empty: then other modules' enums are
// unknown (their parameters become token) and a preset of another module's material has
// no parameters.
MdlModule parseMdlSource(const std::string& source, const std::string& qualifiedName, const MdlModuleResolver& resolve = {});
MdlModule parseMdlModule(const std::string& file, const std::string& qualifiedName, const MdlModuleResolver& resolve = {});

// MDL's type to USD's (§3.5), with `enums` known: an enum is int, a struct or material token.
PXR_NS::SdfValueTypeName usdTypeOfMdl(const std::string& mdlType, bool isEnum);

}  // namespace usdcc::usd
