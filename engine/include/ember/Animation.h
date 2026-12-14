#pragma once
// Skeletal animation: glTF skins and animation clips, played and blended on entities.
//
// World::Instantiate gives every animated model an AnimatorComponent on its root entity and a
// SkinComponent on each skinned mesh. The skeleton's bones are ordinary entities (the model's
// nodes), so you can attach things to a hand or a head with SetParent.
//
//   auto& anim = fox.Get<AnimatorComponent>();
//   anim.Play("Run", 0.25f);                    // cross-fade to another clip over 0.25 s
//
//   // Or a 1D blend space: the parameter picks (and mixes) clips, with their cycles kept in step.
//   anim.blendSpace = {{"Survey", 0.0f}, {"Walk", 1.5f}, {"Run", 5.0f}};
//   anim.UseBlendSpace();
//   anim.blendParameter = horizontalSpeed;      // every frame
//
// Frame order: scripts and systems set the animator -> animation sampling writes the bones'
// local transforms -> the transform system -> rendering builds each skin's bone matrices.

#include "ember/Transform.h"

#include <entt/entt.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ember {

class World;

// --- assets (shared, read-only; owned by the Model) ---------------------------------------
struct AnimationChannel {
    enum class Path { Translation, Rotation, Scale };
    enum class Interpolation { Linear, Step };
    int node = -1; // model node index
    Path path = Path::Translation;
    Interpolation interpolation = Interpolation::Linear;
    std::vector<float> times;
    std::vector<glm::vec4> values; // xyz for translation/scale, (x, y, z, w) quaternion for rotation
};

struct AnimationClip {
    std::string name;
    float duration = 0.0f;
    std::vector<AnimationChannel> channels;
};

struct Skin {
    std::string name;
    std::vector<int> joints;                // model node indices
    std::vector<glm::mat4> inverseBind;     // one per joint
};

// --- components -----------------------------------------------------------------------------
// The most bones one skinned mesh can use (the bone palette is a 128-matrix uniform block).
inline constexpr int kMaxBones = 128;

struct SkinComponent {
    std::vector<entt::entity> joints;
    std::vector<glm::mat4> inverseBind;
    std::vector<glm::mat4> palette; // built every frame: mesh-space skinning matrices
};

struct AnimatorComponent {
    // Filled by World::Instantiate
    std::vector<std::shared_ptr<const AnimationClip>> clips;
    std::vector<entt::entity> nodes;  // model node index -> entity
    std::vector<Transform> restPose;  // model node index -> rest transform

    // Settings (saved in scene files)
    std::string clip;            // clip to play; empty = the first one
    float speed = 1.0f;          // playback rate
    bool playing = true;
    bool loop = true;
    bool inPlace = true;         // keep the root bone from walking off on its own (the game moves the entity)

    struct BlendPoint {
        std::string clip;
        float value = 0.0f;
    };
    std::vector<BlendPoint> blendSpace; // sorted by value
    float blendParameter = 0.0f;

    // Playback API
    int FindClip(std::string_view name) const;
    void Play(std::string_view name, float fadeSeconds = 0.2f); // also leaves blend-space mode
    void UseBlendSpace(float fadeSeconds = 0.2f);
    bool InBlendSpace() const { return m_mode == Mode::BlendSpace; }
    float Phase() const { return m_phase; }  // 0..1 through the current cycle
    float Time() const { return m_time; }     // seconds into the current clip (single-clip mode)
    void SetTime(float seconds) { m_time = seconds; }
    const std::string& CurrentClip() const { return m_currentName; }
    // Clip weights after the last update (for debugging and the editor): name, weight.
    std::vector<std::pair<std::string, float>> weights;

    // Internal (Animation::Update)
    enum class Mode { Clip, BlendSpace };
    Mode m_mode = Mode::Clip;
    int m_current = -1;
    std::string m_currentName;
    float m_time = 0.0f, m_phase = 0.0f;
    float m_fade = 0.0f, m_fadeDuration = 0.0f;
    std::vector<Transform> m_fromPose; // frozen pose we're fading out of
    std::vector<Transform> m_pose;     // last evaluated pose
    bool m_started = false;
};

// Internal: which model nodes the clips animate (computed once per animator).
struct AnimatorMasks {
    std::vector<char> animated, rootMotion;
    std::vector<glm::quat> parentRotation; // each node's parent orientation in model space, at rest
};

namespace Animation {
// Advances every animator and writes the bones' local transforms. Called by World::Update.
void Update(World& world, float dt);
// Rebuilds every SkinComponent palette from the joints' world matrices (after transforms).
void UpdateSkins(World& world);
// Samples one clip at `time` into `pose` (only the nodes it animates are touched).
void Sample(const AnimationClip& clip, float time, std::vector<Transform>& pose);
} // namespace Animation

} // namespace ember
