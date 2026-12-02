#include "fbx_reader.h"

#include "ufbx.h"

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/range3f.h>
#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/tf/stringUtils.h>
#include <pxr/base/vt/array.h>
#include <pxr/usd/ar/asset.h>
#include <pxr/usd/ar/packageUtils.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/kind/registry.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/usd/modelAPI.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdGeom/mesh.h>
#include <pxr/usd/usdGeom/metrics.h>
#include <pxr/usd/usdGeom/primvarsAPI.h>
#include <pxr/usd/usdGeom/subset.h>
#include <pxr/usd/usdGeom/xform.h>
#include <pxr/usd/usdShade/material.h>
#include <pxr/usd/usdShade/materialBindingAPI.h>
#include <pxr/usd/usdShade/shader.h>

#include <cctype>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>

PXR_NAMESPACE_USING_DIRECTIVE
namespace fs = std::filesystem;

namespace usdcc::fbx {

namespace {

// How deep a file's node hierarchy may go (see load()).
constexpr uint32_t kMostNodeLevels = 256;

std::string str(const ufbx_string& s) { return std::string(s.data, s.length); }

// A valid prim name, unique among `taken`.
TfToken uniqueName(std::string name, std::set<std::string>& taken, const char* fallback) {
    if (name.empty()) name = fallback;
    if (std::isdigit(static_cast<unsigned char>(name.front()))) name.insert(name.begin(), '_');
    std::string base = TfMakeValidIdentifier(name);
    std::string unique = base;
    for (int i = 1; taken.count(unique); ++i) unique = base + "_" + std::to_string(i);
    taken.insert(unique);
    return TfToken(unique);
}

std::string safeFileName(std::string name) {
    for (char& c : name) {
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_')) c = '_';
    }
    while (!name.empty() && name.front() == '.') name.erase(name.begin());
    return name;
}

// The names embedded images go by, in the scene's texture order, so read() and
// embeddedImages() agree. Empty for a texture with nothing embedded.
std::vector<std::string> embeddedNames(const ufbx_scene* scene) {
    std::vector<std::string> names(scene->textures.count);
    std::set<std::string> taken;
    for (size_t i = 0; i < scene->textures.count; ++i) {
        const ufbx_texture* texture = scene->textures.data[i];
        if (texture->content.size == 0) continue;
        std::string name;
        for (const ufbx_string* candidate : {&texture->relative_filename, &texture->filename, &texture->absolute_filename}) {
            name = safeFileName(fs::path(str(*candidate)).filename().string());
            if (!name.empty()) break;
        }
        if (name.empty()) name = safeFileName(str(texture->name)) + ".png";
        if (name == ".png") name = "texture.png";
        const fs::path base(name);
        for (int n = 1; taken.count(TfStringToLower(name)); ++n) {
            name = base.stem().string() + "_" + std::to_string(n) + base.extension().string();
        }
        taken.insert(TfStringToLower(name));
        names[i] = name;
    }
    return names;
}

GfMatrix4d matrix(const ufbx_matrix& m) {
    // ufbx's columns are the basis vectors and translation; USD's rows are.
    return GfMatrix4d(m.cols[0].x, m.cols[0].y, m.cols[0].z, 0,  //
                      m.cols[1].x, m.cols[1].y, m.cols[1].z, 0,  //
                      m.cols[2].x, m.cols[2].y, m.cols[2].z, 0,  //
                      m.cols[3].x, m.cols[3].y, m.cols[3].z, 1);
}

struct Loaded {
    ufbx_scene* scene = nullptr;
    ~Loaded() { ufbx_free_scene(scene); }
};

// Through ArResolver, so an FBX on a server reads as one on disk does.
bool load(const std::string& path, const ufbx_load_opts& options, Loaded* loaded, std::string* error) {
    std::shared_ptr<ArAsset> asset = ArGetResolver().OpenAsset(ArResolvedPath(path));
    std::shared_ptr<const char> bytes = asset ? asset->GetBuffer() : nullptr;
    if (!bytes) {
        if (error) *error = "couldn't open " + path;
        return false;
    }
    ufbx_load_opts opts = options;
    // ufbx resolves a texture's relative path against the file's.
    opts.filename = {path.c_str(), path.size()};
    // ufbx's default is no limit, and Writer::writeNode() recurses once a level: a small
    // file nesting a few thousand nodes would overflow the stack (on a worker thread, a
    // small one). Deeper than any real scene; such a file fails to load instead.
    if (opts.node_depth_limit == 0) opts.node_depth_limit = kMostNodeLevels;
    ufbx_error ufbxError;
    loaded->scene = ufbx_load_memory(bytes.get(), asset->GetSize(), &opts, &ufbxError);
    if (!loaded->scene) {
        if (error) *error = std::string(ufbxError.description.data, ufbxError.description.length);
        return false;
    }
    return true;
}

class Writer {
public:
    Writer(const ufbx_scene* scene, const std::string& path, const UsdStageRefPtr& stage)
        : m_scene(scene), m_path(path), m_stage(stage), m_embedded(embeddedNames(scene)) {
        for (size_t i = 0; i < scene->textures.count; ++i) m_textureIndex[scene->textures.data[i]] = i;
    }

    void write(const SdfPath& root) {
        m_root = root;
        std::set<std::string> taken;
        for (size_t i = 0; i < m_scene->root_node->children.count; ++i) {
            writeNode(m_scene->root_node->children.data[i], root, taken);
        }
    }

private:
    void writeNode(const ufbx_node* node, const SdfPath& parent, std::set<std::string>& siblings) {
        const SdfPath path = parent.AppendChild(uniqueName(str(node->name), siblings, "Node"));
        UsdGeomXform xform = UsdGeomXform::Define(m_stage, path);
        const GfMatrix4d local = matrix(node->node_to_parent);
        if (!GfIsClose(local, GfMatrix4d(1.0), 1e-12)) xform.AddTransformOp().Set(local);
        if (!node->visible) xform.MakeInvisible();

        std::set<std::string> children;
        if (node->mesh) writeMesh(node, path.AppendChild(uniqueName(str(node->mesh->name), children, "Mesh")));
        for (size_t i = 0; i < node->children.count; ++i) writeNode(node->children.data[i], path, children);
    }

    void writeMesh(const ufbx_node* node, const SdfPath& path) {
        const ufbx_mesh* mesh = node->mesh;
        UsdGeomMesh usdMesh = UsdGeomMesh::Define(m_stage, path);

        VtVec3fArray points(mesh->vertices.count);
        GfRange3f extent;
        for (size_t i = 0; i < mesh->vertices.count; ++i) {
            const ufbx_vec3& v = mesh->vertices.data[i];
            points[i] = GfVec3f(float(v.x), float(v.y), float(v.z));
            extent.UnionWith(points[i]);
        }

        // Faces of three or more corners; lines and points aren't a mesh's.
        VtIntArray counts;
        VtIntArray indices;
        std::vector<uint32_t> corners;  // the ufbx index of each corner, for face-varying data
        std::vector<uint32_t> faceOf;   // the ufbx face of each USD face
        for (size_t f = 0; f < mesh->faces.count; ++f) {
            const ufbx_face face = mesh->faces.data[f];
            if (face.num_indices < 3) continue;
            counts.push_back(int(face.num_indices));
            faceOf.push_back(uint32_t(f));
            for (uint32_t k = 0; k < face.num_indices; ++k) {
                const uint32_t index = face.index_begin + k;
                corners.push_back(index);
                indices.push_back(int(mesh->vertex_indices.data[index]));
            }
        }
        usdMesh.CreatePointsAttr(VtValue(points));
        usdMesh.CreateFaceVertexCountsAttr(VtValue(counts));
        usdMesh.CreateFaceVertexIndicesAttr(VtValue(indices));
        usdMesh.CreateSubdivisionSchemeAttr(VtValue(UsdGeomTokens->none));
        if (!extent.IsEmpty()) {
            usdMesh.CreateExtentAttr(VtValue(VtVec3fArray{extent.GetMin(), extent.GetMax()}));
        }

        UsdGeomPrimvarsAPI primvars(usdMesh);
        if (mesh->vertex_normal.exists) {
            VtVec3fArray values(mesh->vertex_normal.values.count);
            for (size_t i = 0; i < values.size(); ++i) {
                const ufbx_vec3& n = mesh->vertex_normal.values.data[i];
                values[i] = GfVec3f(float(n.x), float(n.y), float(n.z));
            }
            VtIntArray cornerIndices(corners.size());
            for (size_t i = 0; i < corners.size(); ++i) cornerIndices[i] = int(mesh->vertex_normal.indices.data[corners[i]]);
            UsdGeomPrimvar normals = primvars.CreatePrimvar(TfToken("normals"), SdfValueTypeNames->Normal3fArray,
                                                            UsdGeomTokens->faceVarying);
            normals.Set(values);
            normals.SetIndices(cornerIndices);
        }
        for (size_t set = 0; set < mesh->uv_sets.count; ++set) {
            const ufbx_vertex_vec2& uv = mesh->uv_sets.data[set].vertex_uv;
            if (!uv.exists) continue;
            VtVec2fArray values(uv.values.count);
            for (size_t i = 0; i < values.size(); ++i) values[i] = GfVec2f(float(uv.values.data[i].x), float(uv.values.data[i].y));
            VtIntArray cornerIndices(corners.size());
            for (size_t i = 0; i < corners.size(); ++i) cornerIndices[i] = int(uv.indices.data[corners[i]]);
            // The first set is "st", as UsdPreviewSurface's readers expect; the others st1, st2...
            const TfToken name(set == 0 ? std::string("st") : "st" + std::to_string(set));
            UsdGeomPrimvar primvar =
                primvars.CreatePrimvar(name, SdfValueTypeNames->TexCoord2fArray, UsdGeomTokens->faceVarying);
            primvar.Set(values);
            primvar.SetIndices(cornerIndices);
        }
        if (mesh->vertex_color.exists) {
            VtVec3fArray values(mesh->vertex_color.values.count);
            for (size_t i = 0; i < values.size(); ++i) {
                const ufbx_vec4& c = mesh->vertex_color.values.data[i];
                values[i] = GfVec3f(float(c.x), float(c.y), float(c.z));
            }
            VtIntArray cornerIndices(corners.size());
            for (size_t i = 0; i < corners.size(); ++i) cornerIndices[i] = int(mesh->vertex_color.indices.data[corners[i]]);
            UsdGeomPrimvar color = usdMesh.CreateDisplayColorPrimvar(UsdGeomTokens->faceVarying);
            color.Set(values);
            color.SetIndices(cornerIndices);
        }

        // Materials: the node's, which can differ per instance, at the mesh's indices.
        const ufbx_material_list& materials = node->materials.count ? node->materials : mesh->materials;
        if (materials.count == 0) return;
        if (materials.count == 1 || mesh->face_material.count == 0) {
            bind(usdMesh.GetPrim(), materials.data[0]);
            return;
        }
        std::map<uint32_t, VtIntArray> facesOf;
        for (size_t f = 0; f < faceOf.size(); ++f) {
            const uint32_t slot = mesh->face_material.data[faceOf[f]];
            if (slot < materials.count) facesOf[slot].push_back(int(f));
        }
        std::set<std::string> taken;
        for (auto& [slot, faces] : facesOf) {
            const ufbx_material* material = materials.data[slot];
            const TfToken name = uniqueName(material ? str(material->name) : std::string(), taken, "Material");
            UsdGeomSubset subset =
                UsdGeomSubset::CreateGeomSubset(usdMesh, name, UsdGeomTokens->face, faces,
                                                UsdShadeTokens->materialBind, UsdGeomTokens->partition);
            bind(subset.GetPrim(), material);
        }
    }

    void bind(const UsdPrim& prim, const ufbx_material* material) {
        if (!material) return;
        UsdShadeMaterial usdMaterial = materialFor(material);
        UsdShadeMaterialBindingAPI::Apply(prim).Bind(usdMaterial);
    }

    UsdShadeMaterial materialFor(const ufbx_material* material) {
        if (auto found = m_materials.find(material); found != m_materials.end()) return found->second;
        const SdfPath path = m_root.AppendChild(TfToken("Materials"))
                                 .AppendChild(uniqueName(str(material->name), m_materialNames, "Material"));
        if (!m_stage->GetPrimAtPath(path.GetParentPath())) m_stage->DefinePrim(path.GetParentPath(), TfToken("Scope"));
        UsdShadeMaterial usdMaterial = UsdShadeMaterial::Define(m_stage, path);
        UsdShadeShader surface = UsdShadeShader::Define(m_stage, path.AppendChild(TfToken("PreviewSurface")));
        surface.CreateIdAttr(VtValue(TfToken("UsdPreviewSurface")));
        usdMaterial.CreateSurfaceOutput().ConnectToSource(surface.ConnectableAPI(), TfToken("surface"));
        m_surface = surface;
        m_materialPath = path;

        const ufbx_material_pbr_maps& pbr = material->pbr;
        // Colour and factor multiply, as most shading models do; a texture replaces the colour.
        const double baseFactor = pbr.base_factor.has_value ? pbr.base_factor.value_real : 1.0;
        const ufbx_vec4& base = pbr.base_color.value_vec4;
        input("diffuseColor", SdfValueTypeNames->Color3f, pbr.base_color, "rgb", true,
              VtValue(GfVec3f(float(base.x * baseFactor), float(base.y * baseFactor), float(base.z * baseFactor))));
        input("metallic", SdfValueTypeNames->Float, pbr.metalness, "r", false, VtValue(float(pbr.metalness.value_real)));
        input("roughness", SdfValueTypeNames->Float, pbr.roughness, "r", false,
              VtValue(float(pbr.roughness.has_value ? pbr.roughness.value_real : 0.5)));
        const double emissionFactor = pbr.emission_factor.has_value ? pbr.emission_factor.value_real : 1.0;
        const ufbx_vec3& emission = pbr.emission_color.value_vec3;
        if (pbr.emission_color.texture || emission.x > 0 || emission.y > 0 || emission.z > 0) {
            input("emissiveColor", SdfValueTypeNames->Color3f, pbr.emission_color, "rgb", true,
                  VtValue(GfVec3f(float(emission.x * emissionFactor), float(emission.y * emissionFactor),
                                  float(emission.z * emissionFactor))));
        }
        if (pbr.opacity.has_value && pbr.opacity.value_real < 1.0) {
            surface.CreateInput(TfToken("opacity"), SdfValueTypeNames->Float).Set(float(pbr.opacity.value_real));
        }
        if (const ufbx_texture* normal = pbr.normal_map.texture; normal && pbr.normal_map.texture_enabled) {
            UsdShadeShader reader = texture(normal, false, "normal");
            if (reader) {
                reader.CreateInput(TfToken("scale"), SdfValueTypeNames->Float4).Set(GfVec4f(2, 2, 2, 1));
                reader.CreateInput(TfToken("bias"), SdfValueTypeNames->Float4).Set(GfVec4f(-1, -1, -1, 0));
                surface.CreateInput(TfToken("normal"), SdfValueTypeNames->Normal3f)
                    .ConnectToSource(reader.ConnectableAPI(), TfToken("rgb"));
            }
        }
        m_materials[material] = usdMaterial;
        return usdMaterial;
    }

    // A UsdPreviewSurface input from a ufbx map: its texture when it has one, else `value`.
    void input(const char* name, const SdfValueTypeName& type, const ufbx_material_map& map, const char* channel,
               bool color, const VtValue& value) {
        UsdShadeInput in = m_surface.CreateInput(TfToken(name), type);
        if (map.texture && map.texture_enabled) {
            if (UsdShadeShader reader = texture(map.texture, color, name)) {
                in.ConnectToSource(reader.ConnectableAPI(), TfToken(channel));
                return;
            }
        }
        in.Set(value);
    }

    UsdShadeShader texture(const ufbx_texture* texture, bool color, const char* use) {
        const std::string file = textureFile(texture);
        if (file.empty()) return UsdShadeShader();
        const SdfPath path = m_materialPath.AppendChild(TfToken(std::string(use) + "Texture"));
        UsdShadeShader reader = UsdShadeShader::Define(m_stage, path);
        reader.CreateIdAttr(VtValue(TfToken("UsdUVTexture")));
        reader.CreateInput(TfToken("file"), SdfValueTypeNames->Asset).Set(SdfAssetPath(file));
        reader.CreateInput(TfToken("sourceColorSpace"), SdfValueTypeNames->Token)
            .Set(color ? TfToken("sRGB") : TfToken("raw"));
        reader.CreateInput(TfToken("wrapS"), SdfValueTypeNames->Token).Set(TfToken("repeat"));
        reader.CreateInput(TfToken("wrapT"), SdfValueTypeNames->Token).Set(TfToken("repeat"));
        reader.CreateInput(TfToken("st"), SdfValueTypeNames->Float2)
            .ConnectToSource(stReader().ConnectableAPI(), TfToken("result"));
        reader.CreateOutput(TfToken("rgb"), SdfValueTypeNames->Float3);
        reader.CreateOutput(TfToken("r"), SdfValueTypeNames->Float);
        return reader;
    }

    UsdShadeShader stReader() {
        const SdfPath path = m_materialPath.AppendChild(TfToken("stReader"));
        if (UsdShadeShader existing{m_stage->GetPrimAtPath(path)}) return existing;
        UsdShadeShader reader = UsdShadeShader::Define(m_stage, path);
        reader.CreateIdAttr(VtValue(TfToken("UsdPrimvarReader_float2")));
        reader.CreateInput(TfToken("varname"), SdfValueTypeNames->String).Set(std::string("st"));
        reader.CreateOutput(TfToken("result"), SdfValueTypeNames->Float2);
        return reader;
    }

    // An embedded image as "<file>.fbx[<name>]", served by UsdccFbxPackageResolver; else
    // the file on disk: where the FBX says, absolute, or beside the FBX.
    std::string textureFile(const ufbx_texture* texture) {
        if (auto index = m_textureIndex.find(texture); index != m_textureIndex.end() && !m_embedded[index->second].empty()) {
            return ArJoinPackageRelativePath(m_path, m_embedded[index->second]);
        }
        std::error_code error;
        const fs::path folder = fs::path(m_path).parent_path();
        for (const fs::path& candidate :
             {fs::path(str(texture->absolute_filename)), folder / str(texture->relative_filename),
              folder / fs::path(str(texture->filename)).filename(), fs::path(str(texture->filename))}) {
            if (!candidate.empty() && fs::is_regular_file(candidate, error)) return candidate.lexically_normal().generic_string();
        }
        // Missing: written as the FBX names it, so the import can say which file it wanted.
        const std::string named = str(texture->filename);
        return named.empty() ? str(texture->relative_filename) : named;
    }

    const ufbx_scene* m_scene;
    std::string m_path;
    UsdStageRefPtr m_stage;
    std::vector<std::string> m_embedded;
    std::map<const ufbx_texture*, size_t> m_textureIndex;
    SdfPath m_root;
    std::map<const ufbx_material*, UsdShadeMaterial> m_materials;
    std::set<std::string> m_materialNames;
    UsdShadeShader m_surface;
    SdfPath m_materialPath;
};

}  // namespace

SdfLayerRefPtr read(const std::string& resolvedPath, std::string* error) {
    ufbx_load_opts options = {};
    // Y-up, right-handed, as USD's default and glTF's: the import's correction (§5) then
    // only has to turn Y-up into the stage's. Baked into the geometry and transforms, so
    // nothing hides the conversion on a root transform. The file's units stay.
    options.target_axes = ufbx_axes_right_handed_y_up;
    options.space_conversion = UFBX_SPACE_CONVERSION_MODIFY_GEOMETRY;
    options.geometry_transform_handling = UFBX_GEOMETRY_TRANSFORM_HANDLING_MODIFY_GEOMETRY;
    options.generate_missing_normals = true;
    options.ignore_animation = true;
    Loaded loaded;
    if (!load(resolvedPath, options, &loaded, error)) return {};
    const ufbx_scene* scene = loaded.scene;

    UsdStageRefPtr stage = UsdStage::CreateInMemory();
    std::set<std::string> taken;
    const TfToken rootName = uniqueName(fs::path(resolvedPath).stem().string(), taken, "Root");
    const SdfPath root = SdfPath::AbsoluteRootPath().AppendChild(rootName);
    UsdPrim rootPrim = UsdGeomXform::Define(stage, root).GetPrim();
    UsdModelAPI(rootPrim).SetKind(KindTokens->component);
    stage->SetDefaultPrim(rootPrim);
    UsdGeomSetStageUpAxis(stage, UsdGeomTokens->y);
    UsdGeomSetStageMetersPerUnit(stage, scene->settings.unit_meters > 0 ? double(scene->settings.unit_meters) : 0.01);
    VtDictionary data;
    data["generator"] = VtValue("usdcc FBX (ufbx " + std::to_string(ufbx_version_major(UFBX_VERSION)) + "." +
                                std::to_string(ufbx_version_minor(UFBX_VERSION)) + "." +
                                std::to_string(ufbx_version_patch(UFBX_VERSION)) + ")");
    stage->GetRootLayer()->SetCustomLayerData(data);

    Writer(scene, resolvedPath, stage).write(root);

    SdfLayerRefPtr layer = SdfLayer::CreateAnonymous(".usda");
    layer->TransferContent(stage->GetRootLayer());
    return layer;
}

std::vector<EmbeddedImage> embeddedImages(const std::string& fbxPath) {
    ufbx_load_opts options = {};
    options.ignore_geometry = true;
    options.ignore_animation = true;
    Loaded loaded;
    if (!load(fbxPath, options, &loaded, nullptr)) return {};
    const std::vector<std::string> names = embeddedNames(loaded.scene);
    std::vector<EmbeddedImage> images;
    for (size_t i = 0; i < names.size(); ++i) {
        if (names[i].empty()) continue;
        const ufbx_blob& content = loaded.scene->textures.data[i]->content;
        std::shared_ptr<char> bytes(new char[content.size], std::default_delete<char[]>());
        std::memcpy(bytes.get(), content.data, content.size);
        images.push_back({names[i], bytes, content.size});
    }
    return images;
}

}  // namespace usdcc::fbx
