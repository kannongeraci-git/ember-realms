#include "ember/Model.h"
#include "ember/Assets.h"
#include "ember/FileSystem.h"
#include "ember/Log.h"
#include "ember/Material.h"
#include "ember/Mesh.h"
#include "ember/Texture.h"

#define CGLTF_IMPLEMENTATION
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include <cgltf.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

#include <glm/gtc/type_ptr.hpp>

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <format>
#include <map>
#include <span>

namespace ember {

namespace {

// --- cgltf reads every file through Ember's virtual file system ------------------
cgltf_result VfsRead(const cgltf_memory_options*, const cgltf_file_options*, const char* path, cgltf_size* size,
                     void** data) {
    auto bytes = fs::ReadBytes(path);
    if (!bytes) return cgltf_result_file_not_found;
    void* mem = std::malloc(bytes->size() ? bytes->size() : 1);
    if (!mem) return cgltf_result_out_of_memory;
    std::memcpy(mem, bytes->data(), bytes->size());
    *size = bytes->size();
    *data = mem;
    return cgltf_result_success;
}

void VfsRelease(const cgltf_memory_options*, const cgltf_file_options*, void* data) { std::free(data); }

const char* ResultName(cgltf_result r) {
    switch (r) {
        case cgltf_result_success: return "success";
        case cgltf_result_data_too_short: return "data too short";
        case cgltf_result_unknown_format: return "unknown format";
        case cgltf_result_invalid_json: return "invalid JSON";
        case cgltf_result_invalid_gltf: return "invalid glTF";
        case cgltf_result_invalid_options: return "invalid options";
        case cgltf_result_file_not_found: return "file not found";
        case cgltf_result_io_error: return "I/O error";
        case cgltf_result_out_of_memory: return "out of memory";
        case cgltf_result_legacy_gltf: return "glTF 1.0 is not supported";
        default: return "unknown error";
    }
}

std::string DirectoryOf(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? std::string() : std::string(path.substr(0, slash + 1));
}

std::string StemOf(std::string_view path) {
    const auto slash = path.find_last_of("/\\");
    std::string_view file = slash == std::string_view::npos ? path : path.substr(slash + 1);
    return std::string(file.substr(0, file.find_last_of('.')));
}

TextureWrap WrapFrom(cgltf_int glWrap) {
    switch (glWrap) {
        case 33071: return TextureWrap::ClampToEdge;
        case 33648: return TextureWrap::MirroredRepeat;
        default: return TextureWrap::Repeat;
    }
}

// Loads glTF images once per (image, colour space) and remembers how many were loaded.
class TextureLoader {
public:
    TextureLoader(cgltf_data* data, const cgltf_options& options, std::string path)
        : m_data(data), m_options(options), m_path(std::move(path)), m_dir(DirectoryOf(m_path)) {}

    Handle<Texture> Load(const cgltf_texture_view& view, bool srgb) {
        if (!view.texture || !view.texture->image) return {};
        const cgltf_image* image = view.texture->image;
        const auto key = std::make_pair(cgltf_image_index(m_data, image), srgb);
        if (auto it = m_cache.find(key); it != m_cache.end()) return it->second;

        TextureDesc desc;
        desc.srgb = srgb;
        desc.flipVertically = false; // glTF UV (0,0) is the image's top-left, matching an unflipped upload
        if (const cgltf_sampler* s = view.texture->sampler) desc.wrap = WrapFrom(s->wrap_s);

        const std::string name = std::format("{}#image{}", m_path, key.first);
        Handle<Texture> handle;

        if (image->buffer_view) { // embedded in a .glb (or a buffer)
            const cgltf_buffer_view* bv = image->buffer_view;
            const auto* bytes = static_cast<const std::uint8_t*>(bv->buffer->data) + bv->offset;
            handle = Assets::AddTexture(name, Texture::FromEncoded(std::span(bytes, bv->size), desc, name));
        } else if (image->uri && std::strncmp(image->uri, "data:", 5) == 0) { // base64 data URI
            const char* comma = std::strstr(image->uri, ";base64,");
            if (comma) {
                const char* b64 = comma + 8;
                const std::size_t len = std::strlen(b64);
                std::size_t size = len / 4 * 3;
                if (len >= 1 && b64[len - 1] == '=') --size;
                if (len >= 2 && b64[len - 2] == '=') --size;
                void* decoded = nullptr;
                if (cgltf_load_buffer_base64(&m_options, size, b64, &decoded) == cgltf_result_success) {
                    handle = Assets::AddTexture(
                        name, Texture::FromEncoded(std::span(static_cast<const std::uint8_t*>(decoded), size), desc, name));
                    std::free(decoded);
                }
            }
        } else if (image->uri) { // external file next to the .gltf (shared with other models via the cache)
            std::string uri = image->uri;
            uri.resize(cgltf_decode_uri(uri.data())); // "my%20file.png" -> "my file.png"
            handle = Assets::LoadTexture(m_dir + uri, desc);
        }

        if (handle) ++m_loaded;
        m_cache[key] = handle;
        return handle;
    }

    unsigned Loaded() const { return m_loaded; }

private:
    cgltf_data* m_data;
    const cgltf_options& m_options;
    std::string m_path, m_dir;
    std::map<std::pair<cgltf_size, bool>, Handle<Texture>> m_cache;
    unsigned m_loaded = 0;
};

MaterialRef ConvertMaterial(const cgltf_material& src, TextureLoader& textures, std::size_t index) {
    auto m = Material::CreateLit(src.name ? src.name : std::format("material{}", index));

    if (src.has_pbr_metallic_roughness) {
        const auto& pbr = src.pbr_metallic_roughness;
        m->Set("u_BaseColor", glm::make_vec4(pbr.base_color_factor));
        m->Set("u_Metallic", pbr.metallic_factor);
        m->Set("u_Roughness", pbr.roughness_factor);
        if (auto t = textures.Load(pbr.base_color_texture, true)) m->SetTexture("u_AlbedoMap", t);
        // glTF packs roughness in G and metallic in B; data textures are linear (not sRGB).
        if (auto t = textures.Load(pbr.metallic_roughness_texture, false)) m->SetTexture("u_MetallicRoughnessMap", t);
    }
    if (auto t = textures.Load(src.normal_texture, false)) {
        m->SetTexture("u_NormalMap", t);
        m->Set("u_NormalScale", src.normal_texture.scale != 0.0f ? src.normal_texture.scale : 1.0f);
    }
    if (auto t = textures.Load(src.occlusion_texture, false)) {
        m->SetTexture("u_OcclusionMap", t);
        m->Set("u_OcclusionStrength", src.occlusion_texture.scale != 0.0f ? src.occlusion_texture.scale : 1.0f);
    }

    glm::vec3 emissive = glm::make_vec3(src.emissive_factor);
    if (src.has_emissive_strength) emissive *= src.emissive_strength.emissive_strength;
    m->Set("u_Emissive", emissive);
    if (auto t = textures.Load(src.emissive_texture, true)) m->SetTexture("u_EmissiveMap", t);

    if (src.alpha_mode == cgltf_alpha_mode_mask) {
        m->Set("u_AlphaCutoff", src.alpha_cutoff > 0.0f ? src.alpha_cutoff : 0.5f);
        m->state.alphaTested = true;
    } else if (src.alpha_mode == cgltf_alpha_mode_blend) {
        // True transparency (sorted blending) is a later milestone; alpha-test at 50% for now.
        m->Set("u_AlphaCutoff", 0.5f);
        m->state.alphaTested = true;
    }
    m->state.doubleSided = src.double_sided;
    return m;
}

const cgltf_accessor* FindAttribute(const cgltf_primitive& prim, cgltf_attribute_type type, int index = 0) {
    for (cgltf_size i = 0; i < prim.attributes_count; ++i)
        if (prim.attributes[i].type == type && prim.attributes[i].index == index) return prim.attributes[i].data;
    return nullptr;
}

// Smooth normals for meshes that ship without them (area-weighted face normals).
void ComputeNormals(std::vector<Vertex>& v, const std::vector<std::uint32_t>& idx) {
    for (auto& vert : v) vert.normal = glm::vec3(0.0f);
    for (std::size_t i = 0; i + 2 < idx.size(); i += 3) {
        Vertex &a = v[idx[i]], &b = v[idx[i + 1]], &c = v[idx[i + 2]];
        const glm::vec3 n = glm::cross(b.position - a.position, c.position - a.position);
        a.normal += n;
        b.normal += n;
        c.normal += n;
    }
    for (auto& vert : v)
        vert.normal = glm::dot(vert.normal, vert.normal) > 0.0f ? glm::normalize(vert.normal) : glm::vec3(0, 1, 0);
}

} // namespace

std::shared_ptr<Model> Model::Load(std::string_view assetPath) {
    const auto start = std::chrono::steady_clock::now();
    const std::string path(assetPath);

    auto fileBytes = fs::ReadBytes(path); // must stay alive while cgltf uses it (.glb binary chunk)
    if (!fileBytes) return nullptr;

    cgltf_options options{};
    options.file.read = VfsRead;
    options.file.release = VfsRelease;

    cgltf_data* data = nullptr;
    cgltf_result result = cgltf_parse(&options, fileBytes->data(), fileBytes->size(), &data);
    if (result == cgltf_result_success) result = cgltf_load_buffers(&options, data, path.c_str());
    if (result == cgltf_result_success) result = cgltf_validate(data);
    if (result != cgltf_result_success) {
        EMBER_ERROR("Could not load model '{}': {}", path, ResultName(result));
        if (data) cgltf_free(data);
        return nullptr;
    }

    auto model = std::make_shared<Model>();
    model->path = path;
    TextureLoader textures(data, options, path);

    // Materials
    for (cgltf_size i = 0; i < data->materials_count; ++i)
        model->materials.push_back(ConvertMaterial(data->materials[i], textures, i));
    MaterialRef fallbackMaterial;

    // Meshes: one Ember Mesh per glTF primitive. Track each mesh's local bounds.
    std::vector<std::pair<glm::vec3, glm::vec3>> meshBounds(data->meshes_count,
                                                            {glm::vec3(1e30f), glm::vec3(-1e30f)});
    for (cgltf_size mi = 0; mi < data->meshes_count; ++mi) {
        const cgltf_mesh& srcMesh = data->meshes[mi];
        ModelMesh mesh;
        mesh.name = srcMesh.name ? srcMesh.name : std::format("mesh{}", mi);

        for (cgltf_size pi = 0; pi < srcMesh.primitives_count; ++pi) {
            const cgltf_primitive& prim = srcMesh.primitives[pi];
            if (prim.type != cgltf_primitive_type_triangles) {
                EMBER_WARN("{}: skipping non-triangle primitive in '{}'", path, mesh.name);
                continue;
            }
            const cgltf_accessor* pos = FindAttribute(prim, cgltf_attribute_type_position);
            if (!pos) continue;
            const cgltf_accessor* nrm = FindAttribute(prim, cgltf_attribute_type_normal);
            const cgltf_accessor* uv = FindAttribute(prim, cgltf_attribute_type_texcoord, 0);
            const cgltf_accessor* tan = FindAttribute(prim, cgltf_attribute_type_tangent);
            const cgltf_accessor* joints = FindAttribute(prim, cgltf_attribute_type_joints, 0);
            const cgltf_accessor* weights = FindAttribute(prim, cgltf_attribute_type_weights, 0);

            std::vector<Vertex> verts(pos->count);
            bool readOk = true;
            for (cgltf_size v = 0; v < pos->count; ++v) {
                readOk &= cgltf_accessor_read_float(pos, v, glm::value_ptr(verts[v].position), 3) != 0;
                if (nrm) cgltf_accessor_read_float(nrm, v, glm::value_ptr(verts[v].normal), 3);
                if (uv) cgltf_accessor_read_float(uv, v, glm::value_ptr(verts[v].uv), 2);
                if (tan && nrm) cgltf_accessor_read_float(tan, v, glm::value_ptr(verts[v].tangent), 4);
                meshBounds[mi].first = glm::min(meshBounds[mi].first, verts[v].position);
                meshBounds[mi].second = glm::max(meshBounds[mi].second, verts[v].position);
            }
            if (!readOk) {
                EMBER_WARN("{}: could not read positions of '{}' (compressed or sparse data?)", path, mesh.name);
                continue;
            }

            std::vector<std::uint32_t> indices;
            if (prim.indices) {
                indices.resize(prim.indices->count);
                for (cgltf_size i = 0; i < prim.indices->count; ++i)
                    indices[i] = static_cast<std::uint32_t>(cgltf_accessor_read_index(prim.indices, i));
            } else {
                indices.resize(pos->count);
                for (cgltf_size i = 0; i < pos->count; ++i) indices[i] = static_cast<std::uint32_t>(i);
            }
            if (!nrm) ComputeNormals(verts, indices);

            // Skinning data: bone indices + weights (normalised so they always sum to 1).
            std::vector<SkinVertex> skin;
            if (joints && weights && joints->count == pos->count && weights->count == pos->count) {
                skin.resize(pos->count);
                for (cgltf_size v = 0; v < pos->count; ++v) {
                    cgltf_uint j[4] = {0, 0, 0, 0};
                    cgltf_accessor_read_uint(joints, v, j, 4);
                    skin[v].joints = glm::vec4(float(j[0]), float(j[1]), float(j[2]), float(j[3]));
                    cgltf_accessor_read_float(weights, v, glm::value_ptr(skin[v].weights), 4);
                    const float sum = skin[v].weights.x + skin[v].weights.y + skin[v].weights.z + skin[v].weights.w;
                    skin[v].weights = sum > 0.0f ? skin[v].weights / sum : glm::vec4(1, 0, 0, 0);
                }
            }

            MaterialRef material;
            if (prim.material) material = model->materials[cgltf_material_index(data, prim.material)];
            else {
                if (!fallbackMaterial) fallbackMaterial = Material::CreateLit("default");
                material = fallbackMaterial;
            }

            model->stats.vertices += static_cast<unsigned>(verts.size());
            model->stats.triangles += static_cast<unsigned>(indices.size() / 3);
            mesh.primitives.push_back({std::make_shared<Mesh>(verts, indices, skin.empty() ? nullptr : &skin), material});
        }
        model->stats.primitives += static_cast<unsigned>(mesh.primitives.size());
        model->meshes.push_back(std::move(mesh));
    }

    // Nodes
    model->nodes.resize(data->nodes_count);
    for (cgltf_size ni = 0; ni < data->nodes_count; ++ni) {
        const cgltf_node& src = data->nodes[ni];
        ModelNode& dst = model->nodes[ni];
        dst.name = src.name ? src.name : std::format("node{}", ni);
        if (src.has_matrix) {
            dst.local = Transform::FromMatrix(glm::make_mat4(src.matrix));
        } else {
            if (src.has_translation) dst.local.position = glm::make_vec3(src.translation);
            if (src.has_rotation) // glTF stores (x, y, z, w); glm::quat takes (w, x, y, z)
                dst.local.rotation = glm::quat(src.rotation[3], src.rotation[0], src.rotation[1], src.rotation[2]);
            if (src.has_scale) dst.local.scale = glm::make_vec3(src.scale);
        }
        if (src.mesh) dst.mesh = static_cast<int>(cgltf_mesh_index(data, src.mesh));
        if (src.skin && src.mesh) dst.skin = static_cast<int>(cgltf_skin_index(data, src.skin));
        for (cgltf_size c = 0; c < src.children_count; ++c)
            dst.children.push_back(static_cast<int>(cgltf_node_index(data, src.children[c])));
    }

    const cgltf_scene* scene = data->scene ? data->scene : (data->scenes_count ? &data->scenes[0] : nullptr);
    if (scene) {
        for (cgltf_size i = 0; i < scene->nodes_count; ++i)
            model->roots.push_back(static_cast<int>(cgltf_node_index(data, scene->nodes[i])));
    } else {
        for (cgltf_size ni = 0; ni < data->nodes_count; ++ni)
            if (!data->nodes[ni].parent) model->roots.push_back(static_cast<int>(ni));
    }

    // Model-space bounds: walk the hierarchy and transform each mesh's box corners.
    glm::vec3 bmin(1e30f), bmax(-1e30f);
    auto walk = [&](auto& self, int index, const glm::mat4& parent) -> void {
        const ModelNode& n = model->nodes[std::size_t(index)];
        const glm::mat4 world = parent * n.local.Matrix();
        if (n.mesh >= 0 && meshBounds[std::size_t(n.mesh)].first.x <= meshBounds[std::size_t(n.mesh)].second.x) {
            const auto& [lo, hi] = meshBounds[std::size_t(n.mesh)];
            for (int c = 0; c < 8; ++c) {
                const glm::vec3 corner{(c & 1) ? hi.x : lo.x, (c & 2) ? hi.y : lo.y, (c & 4) ? hi.z : lo.z};
                const glm::vec3 p = glm::vec3(world * glm::vec4(corner, 1.0f));
                bmin = glm::min(bmin, p);
                bmax = glm::max(bmax, p);
            }
        }
        for (int c : n.children) self(self, c, world);
    };
    for (int r : model->roots) walk(walk, r, glm::mat4(1.0f));
    if (bmin.x <= bmax.x) {
        model->boundsMin = bmin;
        model->boundsMax = bmax;
    }

    // Skins: the joints (nodes) and the matrices that take a vertex from the bind pose into each bone's space.
    for (cgltf_size si = 0; si < data->skins_count; ++si) {
        const cgltf_skin& src = data->skins[si];
        Skin skin;
        skin.name = src.name ? src.name : std::format("skin{}", si);
        for (cgltf_size j = 0; j < src.joints_count; ++j) {
            skin.joints.push_back(static_cast<int>(cgltf_node_index(data, src.joints[j])));
            glm::mat4 ibm(1.0f);
            if (src.inverse_bind_matrices) cgltf_accessor_read_float(src.inverse_bind_matrices, j, glm::value_ptr(ibm), 16);
            skin.inverseBind.push_back(ibm);
        }
        if (skin.joints.size() > std::size_t(kMaxBones))
            EMBER_WARN("{}: skin '{}' has {} joints; only the first {} are used", path, skin.name, skin.joints.size(), kMaxBones);
        model->skins.push_back(std::move(skin));
    }

    // Animation clips (translation / rotation / scale; morph-target weights are not supported).
    for (cgltf_size ai = 0; ai < data->animations_count; ++ai) {
        const cgltf_animation& src = data->animations[ai];
        auto clip = std::make_shared<AnimationClip>();
        clip->name = src.name ? src.name : std::format("Animation{}", ai);
        for (cgltf_size ci = 0; ci < src.channels_count; ++ci) {
            const cgltf_animation_channel& ch = src.channels[ci];
            if (!ch.target_node || !ch.sampler) continue;
            AnimationChannel out;
            out.node = static_cast<int>(cgltf_node_index(data, ch.target_node));
            switch (ch.target_path) {
                case cgltf_animation_path_type_translation: out.path = AnimationChannel::Path::Translation; break;
                case cgltf_animation_path_type_rotation: out.path = AnimationChannel::Path::Rotation; break;
                case cgltf_animation_path_type_scale: out.path = AnimationChannel::Path::Scale; break;
                default: continue;
            }
            const cgltf_animation_sampler& smp = *ch.sampler;
            out.interpolation = smp.interpolation == cgltf_interpolation_type_step ? AnimationChannel::Interpolation::Step
                                                                                   : AnimationChannel::Interpolation::Linear;
            const bool cubic = smp.interpolation == cgltf_interpolation_type_cubic_spline;
            const cgltf_size keys = smp.input->count;
            out.times.resize(keys);
            out.values.resize(keys);
            const int comps = out.path == AnimationChannel::Path::Rotation ? 4 : 3;
            for (cgltf_size k = 0; k < keys; ++k) {
                cgltf_accessor_read_float(smp.input, k, &out.times[k], 1);
                // Cubic splines store (in-tangent, value, out-tangent) per key; we use the value, linearly.
                float v[4] = {0, 0, 0, 1};
                cgltf_accessor_read_float(smp.output, cubic ? k * 3 + 1 : k, v, cgltf_size(comps));
                out.values[k] = glm::vec4(v[0], v[1], v[2], comps == 4 ? v[3] : 0.0f);
            }
            if (!out.times.empty()) clip->duration = std::max(clip->duration, out.times.back());
            clip->channels.push_back(std::move(out));
        }
        model->animations.push_back(std::move(clip));
    }

    cgltf_free(data);

    auto& s = model->stats;
    s.meshes = static_cast<unsigned>(model->meshes.size());
    s.materials = static_cast<unsigned>(model->materials.size());
    s.textures = textures.Loaded();
    s.nodes = static_cast<unsigned>(model->nodes.size());
    s.skins = static_cast<unsigned>(model->skins.size());
    s.animations = static_cast<unsigned>(model->animations.size());
    s.loadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    EMBER_INFO("Loaded model {}: {} nodes, {} meshes ({} primitives), {} materials, {} textures, {} tris in {:.0f} ms",
               path, s.nodes, s.meshes, s.primitives, s.materials, s.textures, s.triangles, s.loadMs);
    if (s.animations || s.skins) {
        std::string names;
        for (const auto& a : model->animations) names += std::format("{}{} ({:.2f}s)", names.empty() ? "" : ", ", a->name, a->duration);
        EMBER_INFO("  {} skin(s), {} animation(s): {}", s.skins, s.animations, names);
    }
    return model;
}

std::string Model::Name() const { return StemOf(path); }

} // namespace ember
