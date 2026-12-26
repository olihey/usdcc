#include "usdcc/usd/mdl_catalog.h"

#include "usdcc/core/utf8_path.h"
#include "usdcc/usd/shader_node_catalog.h"

#include <pxr/base/tf/getenv.h>
#include <pxr/base/tf/stringUtils.h>
#include <pxr/base/vt/dictionary.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/sdf/attributeSpec.h>
#include <pxr/usd/sdf/layer.h>
#include <pxr/usd/sdf/primSpec.h>
#include <pxr/usd/sdf/types.h>
#include <pxr/usd/sdr/registry.h>
#include <pxr/usd/sdr/shaderNode.h>
#include <pxr/usd/usdShade/shader.h>
#include <pxr/usd/usdShade/tokens.h>

#include "usdcc/core/log.h"

#include <filesystem>
#include <functional>
#include <system_error>

PXR_NAMESPACE_USING_DIRECTIVE

namespace usdcc::usd {

namespace fs = std::filesystem;

namespace {
// Changes when what's generated does, so old caches are written again.
constexpr int kGeneratorVersion = 4;

const TfToken& mdlToken() {
    static const TfToken token("mdl");
    return token;
}

std::string pathText(const fs::path& path) {
    const std::u8string text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

bool isFile(const std::string& path) {
    std::error_code error;
    return !path.empty() && fs::is_regular_file(core::utf8Path(path), error);
}

std::string normalized(const std::string& path) { return path.empty() ? path : pathText(core::utf8Path(path).lexically_normal()); }

long long modifiedTime(const std::string& file) {
    std::error_code error;
    return static_cast<long long>(fs::last_write_time(core::utf8Path(file), error).time_since_epoch().count());
}

bool isRelativeToLayer(const std::string& asset) { return TfStringStartsWith(asset, "./") || TfStringStartsWith(asset, "../"); }

std::string withoutLeadingColons(const std::string& name) { return TfStringStartsWith(name, "::") ? name.substr(2) : name; }

std::string numberText(double value) { return TfStringify(value); }

VtDictionary parameterMetadata(const MdlParameter& param) {
    VtDictionary metadata;
    if (!param.label.empty()) metadata["label"] = param.label;
    if (!param.page.empty()) metadata["page"] = param.page;
    if (!param.help.empty()) metadata["help"] = param.help;
    if (param.hardRange) {
        metadata["min"] = numberText(param.hardRange->first);
        metadata["max"] = numberText(param.hardRange->second);
    }
    if (param.softRange) {
        metadata["softmin"] = numberText(param.softRange->first);
        metadata["softmax"] = numberText(param.softRange->second);
    }
    if (!param.enumOptions.empty()) {
        std::vector<std::string> options;
        for (const auto& [name, value] : param.enumOptions) options.push_back(name + ":" + std::to_string(value));
        metadata["options"] = TfStringJoin(options, "|");
    }
    if (param.hidden) {
        metadata["hidden"] = std::string("1");
        metadata["widget"] = std::string("null");
    }
    metadata["mdlType"] = param.mdlType;
    return metadata;
}
}  // namespace

std::string mdlIdentifier(const std::string& qualifiedName, const std::string& subIdentifier) {
    return "mdl:" + withoutLeadingColons(qualifiedName) + "::" + subIdentifier;
}

std::vector<std::string> mdlEnvironmentSearchPaths() {
#ifdef _WIN32
    const char* separator = ";";
#else
    const char* separator = ":";
#endif
    std::vector<std::string> folders;
    for (const char* variable : {"MDL_USER_PATH", "MDL_SYSTEM_PATH"}) {
        for (const std::string& folder : TfStringSplit(TfGetenv(variable), separator)) {
            if (!folder.empty()) folders.push_back(folder);
        }
    }
    return folders;
}

MdlCatalog& MdlCatalog::instance() {
    static MdlCatalog catalog;
    return catalog;
}

void MdlCatalog::setSearchPaths(std::vector<std::string> folders) {
    std::lock_guard lock(m_mutex);
    if (folders == m_searchPaths) return;
    m_searchPaths = std::move(folders);
    // Which file a name means, and whether a module is in a search folder, may change.
    m_modules.clear();
    m_misses.clear();
}

std::vector<std::string> MdlCatalog::searchPaths() const {
    std::lock_guard lock(m_mutex);
    return m_searchPaths;
}

void MdlCatalog::setCacheFolder(std::string folder) {
    std::lock_guard lock(m_mutex);
    m_cacheFolder = std::move(folder);
}

std::string MdlCatalog::cacheFolder() const {
    std::lock_guard lock(m_mutex);
    if (!m_cacheFolder.empty()) return m_cacheFolder;
    std::error_code error;
    return pathText(fs::temp_directory_path(error) / "usdcc-mdl");
}

std::map<std::string, std::string> MdlCatalog::modules() const {
    std::map<std::string, std::string> found;
    for (const std::string& root : searchPaths()) {
        std::error_code error;
        const fs::path folder = core::utf8Path(root);
        if (!fs::is_directory(folder, error)) continue;
        for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, error), end; it != end;
             it.increment(error)) {
            if (error) break;
            if (!it->is_regular_file(error) || it->path().extension() != ".mdl") continue;
            const std::string file = normalized(pathText(it->path()));
            const std::string name = mdlModuleNameFor(file, pathText(folder));
            if (!name.empty()) found.emplace(name, file);  // the first folder's stays
        }
    }
    return found;
}

std::string MdlCatalog::findModuleIn(const std::string& qualifiedName, const std::vector<std::string>& roots) {
    const std::string relative = TfStringReplace(withoutLeadingColons(qualifiedName), "::", "/") + ".mdl";
    for (const std::string& root : roots) {
        const std::string file = normalized(pathText(core::utf8Path(root) / core::utf8Path(relative)));
        if (isFile(file)) return file;
    }
    return std::string();
}

std::string MdlCatalog::findModule(const std::string& qualifiedName) const { return findModuleIn(qualifiedName, searchPaths()); }

std::shared_ptr<const MdlModule> MdlCatalog::module(const std::string& qualifiedName) {
    std::lock_guard lock(m_mutex);
    const Entry* entry = entryLocked(qualifiedName, findModule(qualifiedName));
    return entry ? entry->module : nullptr;
}

const MdlCatalog::Entry* MdlCatalog::entryLocked(const std::string& qualifiedName, const std::string& file) {
    if (file.empty()) return nullptr;
    const long long time = modifiedTime(file);
    if (const auto found = m_modules.find(file); found != m_modules.end()) {
        if (found->second.time == time) return &found->second;
        // Edited since: read again. Sdr can't replace a definition it has, so the new ones get
        // identifiers of their own, and the old ones are hidden (supersede()).
        for (const MdlDefinition& definition : found->second.module->definitions) {
            m_superseded.push_back(identifierFor(found->second, definition.subIdentifier));
        }
        ++m_revisions[file];
        m_modules.erase(found);
        m_misses.clear();
    }
    if (!m_parsing.insert(file).second) return nullptr;  // imports going round
    // A module outside the search folders is "::<its name>" in its own folder, and its imports
    // are looked for there too.
    const std::vector<std::string> roots = m_searchPaths;
    const bool inSearchPaths = findModuleIn(qualifiedName, roots) == file;
    const std::string ownRoot = inSearchPaths ? std::string() : pathText(core::utf8Path(file).parent_path());
    const MdlModuleResolver resolve = [this, ownRoot](const std::string& other) -> const MdlModule* {
        std::string found = findModule(other);
        if (found.empty() && !ownRoot.empty()) found = findModuleIn(other, {ownRoot});
        const Entry* entry = entryLocked(other, found);
        return entry ? entry->module.get() : nullptr;
    };
    auto parsed = std::make_shared<MdlModule>(parseMdlModule(file, qualifiedName, resolve));
    m_parsing.erase(file);
    for (const std::string& error : parsed->errors) USDCC_LOG_DEBUG("usdcc.usd", "MDL {}: {}", file, error);
    if (!parsed->read) return nullptr;
    Entry entry;
    entry.module = std::move(parsed);
    entry.time = time;
    entry.revision = m_revisions.count(file) ? m_revisions[file] : 0;
    // Its identifiers: "mdl:<module>::<name>", told apart from another file of the same name
    // when it isn't in a search folder, and from its earlier versions when it was edited.
    entry.identifierModule = withoutLeadingColons(qualifiedName);
    if (!inSearchPaths) entry.identifierModule += TfStringPrintf("@%08zx", std::hash<std::string>()(file) & 0xffffffffu);
    if (entry.revision > 0) entry.identifierModule += "~" + std::to_string(entry.revision + 1);
    return &m_modules.insert_or_assign(file, std::move(entry)).first->second;
}

std::string MdlCatalog::identifierFor(const Entry& entry, const std::string& subIdentifier) {
    return "mdl:" + entry.identifierModule + "::" + subIdentifier;
}

std::string MdlCatalog::cacheFileFor(const Entry& entry) const {
    const std::string& file = entry.module->file;
    const std::size_t key = std::hash<std::string>()(file + "|" + std::to_string(entry.time) + "|" + entry.identifierModule + "|" +
                                                     std::to_string(kGeneratorVersion));
    const std::string stem = pathText(core::utf8Path(file).stem());
    return pathText(core::utf8Path(cacheFolder()) / (stem + "-" + TfStringPrintf("%016zx", key) + ".usda"));
}

std::string MdlCatalog::writeDefinitions(const Entry& entry) {
    const MdlModule& module = *entry.module;
    const std::string out = cacheFileFor(entry);
    if (isFile(out)) return out;
    std::error_code error;
    fs::create_directories(core::utf8Path(out).parent_path(), error);

    SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
    layer->SetDocumentation("MDL definitions of " + module.qualifiedName + " from " + module.file +
                            ", for the Material Editor (usdcc's MDL parser, docs/done/MATERIAL_EDITOR.md §3.5).");
    const TfToken sdrMetadata("sdrMetadata");
    const std::string sourceAsset = "./" + pathText(core::utf8Path(out).filename());
    const std::string role = withoutLeadingColons(module.qualifiedName);
    std::set<std::string> names;
    for (const MdlDefinition& definition : module.definitions) {
        std::string name = TfMakeValidIdentifier(definition.subIdentifier);
        for (int i = 2; !names.insert(name).second; ++i) name = TfMakeValidIdentifier(definition.subIdentifier) + "_" + std::to_string(i);
        SdfPrimSpecHandle prim = SdfPrimSpec::New(layer->GetPseudoRoot(), name, SdfSpecifierDef, "Shader");
        if (!prim) continue;
        VtDictionary metadata;
        metadata["usdccContext"] = std::string(definition.isMaterial ? "surface" : "pattern");
        if (!definition.label.empty()) metadata["label"] = definition.label;
        if (!definition.help.empty()) metadata["help"] = definition.help;
        metadata["role"] = role;
        if (definition.hidden) metadata["hide"] = std::string("1");
        if (!definition.presetOf.empty()) metadata["mdlPresetOf"] = definition.presetOf;
        metadata["mdlModule"] = module.qualifiedName;
        metadata["mdlSubIdentifier"] = definition.subIdentifier;
        metadata["mdlFile"] = module.file;
        prim->SetInfo(sdrMetadata, VtValue(metadata));

        const auto attribute = [&prim](const std::string& attrName, const SdfValueTypeName& type, bool uniform) {
            return SdfAttributeSpec::New(prim, attrName, type, uniform ? SdfVariabilityUniform : SdfVariabilityVarying);
        };
        attribute(UsdShadeTokens->infoId.GetString(), SdfValueTypeNames->Token, true)
            ->SetDefaultValue(VtValue(TfToken(identifierFor(entry, definition.subIdentifier))));
        attribute(UsdShadeTokens->infoImplementationSource.GetString(), SdfValueTypeNames->Token, true)
            ->SetDefaultValue(VtValue(UsdShadeTokens->sourceAsset));
        attribute("info:mdl:sourceAsset", SdfValueTypeNames->Asset, true)->SetDefaultValue(VtValue(SdfAssetPath(sourceAsset)));
        // The parameters' order, which USD would otherwise sort by name: ui_order, then as written.
        std::vector<TfToken> order;
        for (const MdlParameter& param : definition.params) {
            SdfAttributeSpecHandle input = attribute("inputs:" + param.name, param.usdType, param.uniform);
            if (!input) continue;
            order.push_back(input->GetNameToken());
            // As written, a texture's too ("./grid.png", from the module's folder): authoring
            // it makes it a path the stage finds (mdlAuthoredValue()).
            if (!param.defaultValue.IsEmpty()) input->SetDefaultValue(param.defaultValue);
            input->SetInfo(sdrMetadata, VtValue(parameterMetadata(param)));
        }
        prim->SetPropertyOrder(order);
        SdfAttributeSpecHandle output = attribute("outputs:out", definition.outputType, false);
        if (output) {
            VtDictionary outMetadata;
            outMetadata["mdlType"] = definition.returnType;
            output->SetInfo(sdrMetadata, VtValue(outMetadata));
        }
    }
    // Written beside, then moved, so a reader never sees half a file.
    const std::string partial = out + ".partial.usda";
    if (!layer->Export(partial)) return std::string();
    fs::rename(core::utf8Path(partial), core::utf8Path(out), error);
    if (error) {
        fs::remove(core::utf8Path(partial), error);
        return isFile(out) ? out : std::string();
    }
    return out;
}

std::vector<std::string> MdlCatalog::prepare() {
    std::vector<std::string> files;
    for (const auto& [name, file] : modules()) {
        std::lock_guard lock(m_mutex);
        const Entry* entry = entryLocked(name, file);
        if (!entry || entry->module->definitions.empty()) continue;
        const std::string written = writeDefinitions(*entry);
        if (!written.empty()) files.push_back(written);
    }
    return files;
}

int MdlCatalog::registerPrepared(const std::vector<std::string>& files) {
    int added = 0;
    for (const std::string& file : files) {
        {
            std::lock_guard lock(m_mutex);
            if (!m_registered.insert(file).second) continue;
        }
        added += registerShaderDefinitions(file, "mdl");
    }
    supersede();
    return added;
}

void MdlCatalog::supersede() {
    std::vector<std::string> superseded;
    {
        std::lock_guard lock(m_mutex);
        superseded.swap(m_superseded);
    }
    if (superseded.empty()) return;
    // Hidden through MDL's profile, as Sdr keeps them: the palette shows the edited module's.
    ShaderNodeCatalog& catalog = ShaderNodeCatalog::instance();
    const RendererProfile* current = catalog.profile("mdl");
    if (!current) return;
    RendererProfile profile = *current;
    profile.hiddenNodes.insert(profile.hiddenNodes.end(), superseded.begin(), superseded.end());
    catalog.setProfile(std::move(profile));
}

int MdlCatalog::registerAll() {
    const int added = registerPrepared(prepare());
    if (added > 0) ShaderNodeCatalog::instance().notifyChanged();
    return added;
}

std::string MdlCatalog::identifierOf(const std::string& qualifiedName, const std::string& subIdentifier) {
    std::string written;
    std::string identifier;
    {
        std::lock_guard lock(m_mutex);
        const Entry* entry = entryLocked(qualifiedName, findModule(qualifiedName));
        if (!entry) return std::string();
        const MdlDefinition* definition = entry->module->definition(subIdentifier);
        if (!definition) return std::string();
        identifier = identifierFor(*entry, definition->subIdentifier);
        if (SdrRegistry::GetInstance().GetShaderNodeByIdentifier(TfToken(identifier))) return identifier;
        written = writeDefinitions(*entry);
    }
    if (written.empty()) return std::string();
    if (registerPrepared({written}) > 0) ShaderNodeCatalog::instance().notifyChanged();
    return SdrRegistry::GetInstance().GetShaderNodeByIdentifier(TfToken(identifier)) ? identifier : std::string();
}

MdlCatalog::Located MdlCatalog::locate(const UsdShadeShader& shader) const {
    Located located;
    SdfAssetPath asset;
    if (!shader.GetSourceAsset(&asset, mdlToken())) return located;
    located.asset = asset.GetAssetPath();
    located.resolved = asset.GetResolvedPath();
    TfToken subIdentifier;
    shader.GetSourceAssetSubIdentifier(&subIdentifier, mdlToken());
    located.subIdentifier = subIdentifier.GetString();
    if (located.subIdentifier.empty() && !located.asset.empty()) located.subIdentifier = pathText(core::utf8Path(located.asset).stem());
    return located;
}

std::string MdlCatalog::findInSearchPaths(const std::string& asset) const {
    if (asset.empty() || isRelativeToLayer(asset) || core::utf8Path(asset).is_absolute()) return std::string();
    for (const std::string& root : searchPaths()) {
        const std::string file = normalized(pathText(core::utf8Path(root) / core::utf8Path(asset)));
        if (isFile(file)) return file;
    }
    return std::string();
}

void MdlCatalog::findFile(Located& located) const {
    // "./x.mdl" and "../x.mdl" are the layer's, as USD resolves them; a bare "x.mdl" or
    // "a/b.mdl" a search folder's first, as a renderer looks, and only then beside the layer.
    const bool absolute = core::utf8Path(located.asset).is_absolute();
    if (const std::string file = findInSearchPaths(located.asset); !file.empty()) {
        located.file = file;
        for (const std::string& root : searchPaths()) {
            located.qualifiedName = mdlModuleNameFor(file, root);
            if (!located.qualifiedName.empty()) return;
        }
        return;
    }
    const std::string file = !located.resolved.empty() ? located.resolved : absolute ? located.asset
                                                                                     : std::string();
    if (!isFile(file)) return;
    located.file = normalized(file);
    for (const std::string& root : searchPaths()) {
        located.qualifiedName = mdlModuleNameFor(located.file, root);
        if (!located.qualifiedName.empty()) return;
    }
    located.qualifiedName = "::" + pathText(core::utf8Path(file).stem());
}

SdrShaderNodeConstPtr MdlCatalog::definitionFor(const UsdShadeShader& shader) {
    Located located = locate(shader);
    if (located.asset.empty()) return nullptr;
    // What wasn't found isn't looked for again until the search folders or a module change.
    const std::string key = located.asset + "\n" + located.resolved + "\n" + located.subIdentifier;
    {
        std::lock_guard lock(m_mutex);
        if (m_misses.count(key)) return nullptr;
    }
    findFile(located);
    std::string written;
    std::string identifier;
    {
        std::lock_guard lock(m_mutex);
        const auto miss = [&](std::string why) {
            m_misses[key] = std::move(why);
            return nullptr;
        };
        if (located.file.empty()) {
            return miss("Can't find the MDL module " + located.asset + ": add its folder to Settings > Materials > MDL search folders");
        }
        const Entry* entry = entryLocked(located.qualifiedName, located.file);
        if (!entry) return miss("Can't read the MDL module " + located.file);
        const MdlDefinition* definition = entry->module->definition(located.subIdentifier);
        if (!definition) return miss("The MDL module " + located.file + " has no " + located.subIdentifier);
        identifier = identifierFor(*entry, definition->subIdentifier);
        if (SdrShaderNodeConstPtr known = SdrRegistry::GetInstance().GetShaderNodeByIdentifier(TfToken(identifier))) return known;
        written = writeDefinitions(*entry);
    }
    if (written.empty()) return nullptr;
    if (registerPrepared({written}) > 0) ShaderNodeCatalog::instance().notifyChanged();
    return SdrRegistry::GetInstance().GetShaderNodeByIdentifier(TfToken(identifier));
}

std::string MdlCatalog::whyNoDefinition(const UsdShadeShader& shader) {
    const Located located = locate(shader);
    if (located.asset.empty() || definitionFor(shader)) return std::string();
    std::lock_guard lock(m_mutex);
    const auto found = m_misses.find(located.asset + "\n" + located.resolved + "\n" + located.subIdentifier);
    return found == m_misses.end() ? "No definition of " + located.subIdentifier + " in " + located.asset : found->second;
}

std::string MdlCatalog::assetPathFor(const std::string& qualifiedName, const std::string& file) const {
    const std::string found = findModule(qualifiedName);
    if (found.empty() || found != normalized(file)) return std::string();
    return TfStringReplace(withoutLeadingColons(qualifiedName), "::", "/") + ".mdl";
}

MdlAnchoring anchorMdlModules(const SdfLayerHandle& layer) {
    MdlAnchoring result;
    if (!layer) return result;
    static const TfToken sourceAsset("info:mdl:sourceAsset");
    std::vector<SdfPath> attributes;
    layer->Traverse(SdfPath::AbsoluteRootPath(), [&attributes](const SdfPath& path) {
        if (path.IsPropertyPath() && path.GetNameToken() == sourceAsset) attributes.push_back(path);
    });
    std::set<std::string> missing;
    for (const SdfPath& path : attributes) {
        const SdfAttributeSpecHandle attribute = layer->GetAttributeAtPath(path);
        if (!attribute || !attribute->HasDefaultValue() || !attribute->GetDefaultValue().IsHolding<SdfAssetPath>()) continue;
        const std::string asset = attribute->GetDefaultValue().UncheckedGet<SdfAssetPath>().GetAssetPath();
        if (asset.empty() || isRelativeToLayer(asset) || core::utf8Path(asset).is_absolute()) continue;
        const std::string file = MdlCatalog::instance().findInSearchPaths(asset);
        if (file.empty()) {
            if (missing.insert(asset).second) result.missing.push_back(asset);
            continue;
        }
        attribute->SetDefaultValue(VtValue(SdfAssetPath(file)));
        ++result.anchored;
    }
    return result;
}

VtValue mdlAuthoredValue(const SdrShaderNode& definition, const VtValue& value, const std::string& layerFolder) {
    if (definition.GetSourceType() != mdlToken() || !value.IsHolding<SdfAssetPath>()) return value;
    const std::string path = value.UncheckedGet<SdfAssetPath>().GetAssetPath();
    if (!isRelativeToLayer(path)) return value;
    const auto file = definition.GetMetadata().find(TfToken("mdlFile"));
    if (file == definition.GetMetadata().end()) return value;
    const fs::path absolute = (core::utf8Path(file->second).parent_path() / core::utf8Path(path)).lexically_normal();
    if (layerFolder.empty()) return VtValue(SdfAssetPath(pathText(absolute)));
    const fs::path relative = absolute.lexically_relative(core::utf8Path(layerFolder));
    if (relative.empty()) return VtValue(SdfAssetPath(pathText(absolute)));
    const std::string text = pathText(relative);
    return VtValue(SdfAssetPath(TfStringStartsWith(text, "..") ? text : "./" + text));
}

}  // namespace usdcc::usd
