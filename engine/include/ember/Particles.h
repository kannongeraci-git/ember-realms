#pragma once
// CPU particle system. Each ParticleEmitterComponent owns a pool of particles that are spawned at
// the entity, simulated every frame (velocity, gravity, drag, size and colour over life) and drawn
// as camera-facing billboards into the HDR buffer, so bright additive fire glows after tone mapping.
//
//   auto& fire = torch.Add<ParticleEmitterComponent>(ParticlePreset("Fire"));
//   fire.rate = 80.0f;
//   sparks.Get<ParticleEmitterComponent>().Burst(40);   // one-off puff
//
// The emitter's rotation aims `velocity` (its scale is ignored: sizes are metres); particles live in world space (moving the emitter
// leaves a trail). The look of a particle is procedural (shape), so no textures are needed.

#include <glm/glm.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ember {

class World;

struct ParticleEmitterComponent {
    enum class Blend { Additive, Alpha };
    enum class Shape { Soft, Smoke, Spark };

    // --- emission ---
    bool emitting = true;
    float rate = 30.0f;          // particles per second while emitting
    int burstOnStart = 0;        // particles released the first frame
    int maxParticles = 500;
    float lifetimeMin = 0.8f, lifetimeMax = 1.6f;
    float spawnRadius = 0.1f;    // random point inside a sphere...
    glm::vec3 spawnBox{0.0f};    // ...plus a random point inside this box (half extents, local axes)

    // --- motion ---
    glm::vec3 velocity{0.0f, 1.0f, 0.0f}; // initial velocity in the emitter's local axes
    float spread = 0.2f;         // 0 = exactly along velocity, 1 = any direction
    float speedVariation = 0.3f; // +- fraction of the speed
    glm::vec3 gravity{0.0f};     // world space, m/s^2 (negative y falls, positive rises)
    float drag = 0.0f;           // per second; slows particles down
    float spin = 0.0f;           // max random spin, radians per second

    // --- look ---
    float sizeStart = 0.2f, sizeEnd = 0.05f; // radius in metres
    float sizeVariation = 0.2f;
    glm::vec4 colorStart{1.0f, 0.6f, 0.2f, 1.0f}; // linear RGB + alpha
    glm::vec4 colorEnd{0.8f, 0.1f, 0.0f, 0.0f};
    float intensity = 1.0f;      // brightness multiplier (> 1 glows)
    Blend blend = Blend::Additive;
    Shape shape = Shape::Soft;
    float stretch = 0.0f;        // > 0 stretches particles along their motion (sparks, rain)
    std::string preset;          // the preset this started from (shown in the editor)

    // --- runtime (not saved) ---
    struct Particle {
        glm::vec3 position, velocity;
        float age, life, size, rotation, spinRate, seed;
    };
    std::vector<Particle> particles;
    float emitAccumulator = 0.0f;
    int pendingBurst = 0;
    bool started = false;
    std::uint32_t rng = 0x9E3779B9u;

    void Burst(int count) { pendingBurst += count; }
    void Clear() { particles.clear(); emitAccumulator = 0.0f; pendingBurst = 0; started = false; }
};

// Ready-made looks: "Fire", "Smoke", "Sparks", "Dust", "Magic", "Fountain". Unknown names give the default.
ParticleEmitterComponent ParticlePreset(std::string_view name);
const std::vector<std::string>& ParticlePresetNames();

namespace Particles {
void Update(World& world, float dt);                     // spawn + simulate (World::Update calls this)
void Submit(World& world, const glm::vec3& cameraPos);   // hand this frame's particles to the Renderer
std::size_t LiveCount(World& world);
} // namespace Particles

} // namespace ember
