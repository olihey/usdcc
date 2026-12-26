#pragma once

#include "usdcc/usd/mdl_module.h"

#include <pxr/pxr.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdr/declare.h>

#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE
class UsdShadeShader;
PXR_NAMESPACE_CLOSE_SCOPE

namespace usdcc::usd {

// MDL's shader nodes for the Material Editor (docs/done/MATERIAL_EDITOR.md §3.5): modules found in
// search folders, parsed by our own parser (mdl_module.h), written as generated definitions
// (.usda, as Cycles' are, §3.4) to a cache folder, and given to Sdr as shading system "mdl"
// with identifiers "mdl:<module>::<subIdentifier>". MDL shader prims have no info:id, so
// definitionFor() finds theirs by source asset and subIdentifier. Qt-free.
//
// Parsing and writing may run on another thread (prepare()); giving Sdr the result
// (registerPrepared(), definitionFor()) is for the main thread.
class MdlCatalog {
public:
    static MdlCatalog& instance();

    // Folders modules are found in, in order: ::a::b is <folder>/a/b.mdl in the first that has it.
    // Changing them forgets what was parsed, but not what Sdr was given.
    void setSearchPaths(std::vector<std::string> folders);
    std::vector<std::string> searchPaths() const;
    // Where generated definitions go; a folder in the temp folder if never set.
    void setCacheFolder(std::string folder);
    std::string cacheFolder() const;

    // Every module in the search folders: qualified name → file. The first folder wins.
    std::map<std::string, std::string> modules() const;
    // A module's file, or "" where no search folder has it.
    std::string findModule(const std::string& qualifiedName) const;
    // A bare asset path as a shader names a module, "OmniPBR.mdl" or "a/b.mdl": its file in
    // the first search folder that has it, or "". "" for "./x.mdl" or an absolute path too.
    std::string findInSearchPaths(const std::string& asset) const;
    // A module, parsed the first time it's asked for, and again when its file changed.
    // Null where it can't be found.
    std::shared_ptr<const MdlModule> module(const std::string& qualifiedName);

    // Parses every module and writes its generated definitions where they're stale: the
    // files to register. Thread-safe.
    std::vector<std::string> prepare();
    // Gives Sdr what prepare() wrote. How many nodes were added. Main thread.
    int registerPrepared(const std::vector<std::string>& files);
    // Both at once, on this thread, telling the catalog if anything was added.
    int registerAll();

    // The Sdr identifier of a module's definition, registering the module if it isn't yet;
    // "" where there's no such module or definition. Main thread. Usually
    // mdlIdentifier(qualifiedName, subIdentifier), but not for a module edited since it was
    // first read, whose definitions are new ones.
    std::string identifierOf(const std::string& qualifiedName, const std::string& subIdentifier);

    // An MDL shader prim's definition: by info:mdl:sourceAsset and its subIdentifier,
    // parsing and registering the module the first time. Null if it can't be found, and
    // then not looked for again until the search folders or a module change.
    PXR_NS::SdrShaderNodeConstPtr definitionFor(const PXR_NS::UsdShadeShader& shader);
    // Why definitionFor() has none, for a node's warning: "" if it has one, or isn't MDL.
    std::string whyNoDefinition(const PXR_NS::UsdShadeShader& shader);

    // The asset path a new shader names `file`, the module `qualifiedName`, by: "a/b.mdl",
    // which a renderer finds in its MDL search paths (as Omniverse's files do), where the
    // search folders find this file by that name. Else "": name the file itself.
    std::string assetPathFor(const std::string& qualifiedName, const std::string& file) const;

private:
    struct Entry {
        std::shared_ptr<const MdlModule> module;
        long long time = 0;           // the file's, when read
        int revision = 0;             // how often it was read again, edited
        std::string identifierModule; // what its identifiers have between "mdl:" and "::<name>"
    };
    struct Located {
        std::string asset;     // as authored
        std::string resolved;  // as USD resolved it, or ""
        std::string subIdentifier;
        std::string file;
        std::string qualifiedName;
    };
    Located locate(const PXR_NS::UsdShadeShader& shader) const;
    void findFile(Located& located) const;
    static std::string findModuleIn(const std::string& qualifiedName, const std::vector<std::string>& roots);
    const Entry* entryLocked(const std::string& qualifiedName, const std::string& file);
    static std::string identifierFor(const Entry& entry, const std::string& subIdentifier);
    std::string writeDefinitions(const Entry& entry);
    std::string cacheFileFor(const Entry& entry) const;
    // Hides definitions of modules read again since (main thread).
    void supersede();

    mutable std::recursive_mutex m_mutex;
    std::vector<std::string> m_searchPaths;
    std::string m_cacheFolder;
    std::map<std::string, Entry> m_modules;            // by file
    std::map<std::string, int> m_revisions;            // by file, across search path changes
    std::vector<std::string> m_superseded;             // identifiers to hide
    std::map<std::string, std::string> m_misses;       // shaders' assets with no definition → why
    std::set<std::string> m_parsing;                   // files being parsed, against import loops
    std::set<std::string> m_registered;                // generated files Sdr has
};

// The Sdr identifier of a module's definition: "mdl:OmniSurface::OmniImage::foo".
std::string mdlIdentifier(const std::string& qualifiedName, const std::string& subIdentifier);

// What anchorMdlModules() did to a layer.
struct MdlAnchoring {
    int anchored = 0;                  // module paths made absolute
    std::vector<std::string> missing;  // bare module paths no search folder has, once each
};

// For a renderer that doesn't know usdcc's MDL search folders, as ovrtx doesn't (it has no
// setting for them; docs/done/MATERIAL_EDITOR.md §3.5, milestone B): each MDL shader's bare module
// path ("OmniPBR.mdl", "a/b.mdl") in `layer` that a search folder has, made that file's
// absolute path, in place. Sdf-level, as a flattened snapshot is one layer. Others are left:
// "./x.mdl" and absolute ones were anchored by flattening, and a missing one may still be in
// the renderer's own library.
MdlAnchoring anchorMdlModules(const PXR_NS::SdfLayerHandle& layer);

// A definition's default, or another value, as an MDL input of `definition` is authored: a
// texture beside its module ("./grid.png") made relative to the layer in `layerFolder`, or
// absolute where that's "" (an anonymous layer). Anything else as it is.
PXR_NS::VtValue mdlAuthoredValue(const PXR_NS::SdrShaderNode& definition, const PXR_NS::VtValue& value,
                                 const std::string& layerFolder);

// The search folders from MDL's own variables, MDL_USER_PATH then MDL_SYSTEM_PATH, each a
// list split as PATH is.
std::vector<std::string> mdlEnvironmentSearchPaths();

}  // namespace usdcc::usd
