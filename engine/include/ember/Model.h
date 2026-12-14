#pragma once
// glTF 2.0 model loading (.gltf + .bin + images, or single-file .glb).
//
// A Model is a shared, read-only asset: GPU meshes, materials and the node hierarchy.
// World::Instantiate() copies the hierarchy into entities that *share* the meshes and
// materials, so 50 trucks cost one upload.
//
//   auto truck = Assets::LoadModel("assets/models/CesiumMilkTruck.glb");
//   Entity t = world.Instantiate(*truck, "Truck");

#include "ember/Animation.h"
#include "ember/Transform.h"

#include <glm/glm.hpp>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ember {

class Mesh;
class Material;

// One drawable piece: a mesh drawn with a material. Both are shared.
struct Renderable {
    std::shared_ptr<Mesh> mesh;
    std::shared_ptr<Material> material;
};

struct ModelNode {
    std::string name;
    Transform local;
    int mesh = -1;             // index into Model::meshes, -1 = none
    int skin = -1;             // index into Model::skins, -1 = not skinned
    std::vector<int> children; // indices into Model::nodes
};

struct ModelMesh {
    std::string name;
    std::vector<Renderable> primitives; // one per glTF primitive (each has its own material)
};

struct ModelStats {
    unsigned meshes = 0, primitives = 0, materials = 0, textures = 0, nodes = 0, skins = 0, animations = 0;
    unsigned vertices = 0, triangles = 0;
    double loadMs = 0.0;
};

class Model {
public:
    // Prefer Assets::LoadModel (cached). Returns nullptr on failure.
    static std::shared_ptr<Model> Load(std::string_view assetPath);

    // File name without folder or extension ("CesiumMilkTruck").
    std::string Name() const;

    std::string path;
    std::vector<ModelMesh> meshes;
    std::vector<std::shared_ptr<Material>> materials;
    std::vector<ModelNode> nodes;
    std::vector<int> roots; // top-level nodes of the default scene
    std::vector<Skin> skins;
    std::vector<std::shared_ptr<const AnimationClip>> animations;
    glm::vec3 boundsMin{0.0f}, boundsMax{0.0f}; // model space, at rest pose
    ModelStats stats;
};

} // namespace ember
