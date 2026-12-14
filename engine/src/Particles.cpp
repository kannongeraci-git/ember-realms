#include "ember/Particles.h"
#include "ember/Profiler.h"
#include "ember/Renderer.h"
#include "ember/World.h"

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>

namespace ember {

namespace {

// xorshift32: tiny, fast and good enough for visual randomness.
float Random01(std::uint32_t& s) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return float(s >> 8) * (1.0f / 16777216.0f);
}
float RandomRange(std::uint32_t& s, float lo, float hi) { return lo + (hi - lo) * Random01(s); }
glm::vec3 RandomInSphere(std::uint32_t& s) {
    for (int i = 0; i < 8; ++i) {
        const glm::vec3 p{RandomRange(s, -1, 1), RandomRange(s, -1, 1), RandomRange(s, -1, 1)};
        if (glm::dot(p, p) <= 1.0f) return p;
    }
    return glm::vec3(0.0f);
}
glm::vec3 RandomDirection(std::uint32_t& s) {
    const float z = RandomRange(s, -1.0f, 1.0f), a = RandomRange(s, 0.0f, glm::two_pi<float>());
    const float r = std::sqrt(std::max(0.0f, 1.0f - z * z));
    return {r * std::cos(a), r * std::sin(a), z};
}

void Spawn(ParticleEmitterComponent& em, const glm::mat4& world) {
    if (int(em.particles.size()) >= em.maxParticles) return;
    auto& s = em.rng;
    ParticleEmitterComponent::Particle p{};
    // Emitter settings are in metres whatever the entity's scale (an emitter on a bone of a model
    // imported in centimetres must not shrink 100x), so only the rotation of the transform is used.
    glm::mat3 basis = glm::mat3(world);
    for (int c = 0; c < 3; ++c) {
        const float len = glm::length(basis[c]);
        basis[c] = len > 1e-8f ? basis[c] / len : glm::vec3(0.0f);
    }
    const glm::vec3 local = RandomInSphere(s) * em.spawnRadius +
                            glm::vec3(RandomRange(s, -1, 1), RandomRange(s, -1, 1), RandomRange(s, -1, 1)) * em.spawnBox;
    p.position = glm::vec3(world[3]) + basis * local;

    glm::vec3 v = basis * em.velocity;
    const float speed = glm::length(v);
    if (speed > 1e-5f) {
        glm::vec3 dir = glm::normalize(glm::mix(v / speed, RandomDirection(s), std::clamp(em.spread, 0.0f, 1.0f)));
        if (glm::dot(dir, dir) < 1e-6f) dir = v / speed;
        v = glm::normalize(dir) * speed * (1.0f + RandomRange(s, -em.speedVariation, em.speedVariation));
    } else if (em.spread > 0.0f) {
        v = RandomDirection(s) * em.spread;
    }
    p.velocity = v;
    p.life = RandomRange(s, em.lifetimeMin, std::max(em.lifetimeMin, em.lifetimeMax));
    p.size = 1.0f + RandomRange(s, -em.sizeVariation, em.sizeVariation);
    p.rotation = RandomRange(s, 0.0f, glm::two_pi<float>());
    p.spinRate = RandomRange(s, -em.spin, em.spin);
    p.seed = Random01(s);
    em.particles.push_back(p);
}

} // namespace

// ---------------------------------------------------------------------------------------------
ParticleEmitterComponent ParticlePreset(std::string_view name) {
    using E = ParticleEmitterComponent;
    E e;
    e.preset = std::string(name);
    if (name == "Fire") {
        e.rate = 70.0f;
        e.maxParticles = 300;
        e.lifetimeMin = 0.45f;
        e.lifetimeMax = 0.9f;
        e.spawnRadius = 0.12f;
        e.velocity = {0.0f, 0.9f, 0.0f};
        e.spread = 0.15f;
        e.gravity = {0.0f, 1.6f, 0.0f}; // hot air rises
        e.drag = 0.6f;
        e.spin = 1.5f;
        e.sizeStart = 0.22f;
        e.sizeEnd = 0.04f;
        e.colorStart = {1.0f, 0.5f, 0.12f, 0.7f};
        e.colorEnd = {0.9f, 0.12f, 0.02f, 0.0f};
        e.intensity = 2.2f;
        e.blend = E::Blend::Additive;
        e.shape = E::Shape::Smoke;
    } else if (name == "Smoke") {
        e.rate = 9.0f;
        e.maxParticles = 120;
        e.lifetimeMin = 2.5f;
        e.lifetimeMax = 4.0f;
        e.spawnRadius = 0.15f;
        e.velocity = {0.0f, 0.6f, 0.0f};
        e.spread = 0.12f;
        e.gravity = {0.15f, 0.25f, 0.0f}; // a slight breeze
        e.drag = 0.3f;
        e.spin = 0.6f;
        e.sizeStart = 0.18f;
        e.sizeEnd = 0.9f;
        e.colorStart = {0.09f, 0.085f, 0.08f, 0.4f};
        e.colorEnd = {0.16f, 0.16f, 0.16f, 0.0f};
        e.intensity = 1.0f;
        e.blend = E::Blend::Alpha;
        e.shape = E::Shape::Smoke;
    } else if (name == "Sparks") {
        e.rate = 14.0f;
        e.maxParticles = 200;
        e.lifetimeMin = 0.5f;
        e.lifetimeMax = 1.2f;
        e.spawnRadius = 0.05f;
        e.velocity = {0.0f, 3.0f, 0.0f};
        e.spread = 0.45f;
        e.speedVariation = 0.5f;
        e.gravity = {0.0f, -6.0f, 0.0f};
        e.drag = 0.4f;
        e.sizeStart = 0.025f;
        e.sizeEnd = 0.01f;
        e.sizeVariation = 0.4f;
        e.colorStart = {1.0f, 0.75f, 0.35f, 1.0f};
        e.colorEnd = {1.0f, 0.3f, 0.05f, 0.0f};
        e.intensity = 8.0f;
        e.stretch = 0.06f;
        e.blend = E::Blend::Additive;
        e.shape = E::Shape::Spark;
    } else if (name == "Dust") {
        e.emitting = false; // released in bursts (footsteps, landings)
        e.rate = 0.0f;
        e.maxParticles = 200;
        e.lifetimeMin = 0.5f;
        e.lifetimeMax = 1.1f;
        e.spawnRadius = 0.15f;
        e.velocity = {0.0f, 0.4f, 0.0f};
        e.spread = 0.8f;
        e.gravity = {0.0f, -0.3f, 0.0f};
        e.drag = 2.0f;
        e.spin = 1.0f;
        e.sizeStart = 0.08f;
        e.sizeEnd = 0.3f;
        e.colorStart = {0.55f, 0.48f, 0.38f, 0.55f};
        e.colorEnd = {0.6f, 0.55f, 0.47f, 0.0f};
        e.blend = E::Blend::Alpha;
        e.shape = E::Shape::Smoke;
    } else if (name == "Magic") {
        e.rate = 40.0f;
        e.maxParticles = 300;
        e.lifetimeMin = 1.0f;
        e.lifetimeMax = 2.0f;
        e.spawnRadius = 0.5f;
        e.velocity = {0.0f, 0.3f, 0.0f};
        e.spread = 1.0f;
        e.gravity = {0.0f, 0.4f, 0.0f};
        e.drag = 0.5f;
        e.sizeStart = 0.06f;
        e.sizeEnd = 0.0f;
        e.colorStart = {0.35f, 0.6f, 1.0f, 1.0f};
        e.colorEnd = {0.8f, 0.3f, 1.0f, 0.0f};
        e.intensity = 5.0f;
        e.blend = E::Blend::Additive;
        e.shape = E::Shape::Spark;
    } else if (name == "Fountain") {
        e.rate = 120.0f;
        e.maxParticles = 600;
        e.lifetimeMin = 1.2f;
        e.lifetimeMax = 1.6f;
        e.spawnRadius = 0.05f;
        e.velocity = {0.0f, 5.0f, 0.0f};
        e.spread = 0.08f;
        e.speedVariation = 0.1f;
        e.gravity = {0.0f, -9.81f, 0.0f};
        e.sizeStart = 0.04f;
        e.sizeEnd = 0.06f;
        e.colorStart = {0.6f, 0.8f, 1.0f, 0.8f};
        e.colorEnd = {0.8f, 0.9f, 1.0f, 0.0f};
        e.intensity = 1.5f;
        e.stretch = 0.05f;
        e.blend = E::Blend::Alpha;
        e.shape = E::Shape::Soft;
    } else {
        e.preset = "Custom";
    }
    return e;
}

const std::vector<std::string>& ParticlePresetNames() {
    static const std::vector<std::string> names = {"Fire", "Smoke", "Sparks", "Dust", "Magic", "Fountain"};
    return names;
}

// ---------------------------------------------------------------------------------------------
void Particles::Update(World& world, float dt) {
    EMBER_PROFILE_SCOPE("Particles");
    for (auto [e, t, em] : world.Registry().view<TransformComponent, ParticleEmitterComponent>().each()) {
        if (!em.started) {
            em.started = true;
            em.rng ^= std::uint32_t(entt::to_integral(e)) * 2654435761u + 1u;
            em.pendingBurst += em.burstOnStart;
        }
        // Simulate: semi-implicit Euler with exponential drag.
        const float dragFactor = std::exp(-em.drag * dt);
        for (auto& p : em.particles) {
            p.velocity = (p.velocity + em.gravity * dt) * dragFactor;
            p.position += p.velocity * dt;
            p.rotation += p.spinRate * dt;
            p.age += dt;
        }
        std::erase_if(em.particles, [](const auto& p) { return p.age >= p.life; });

        // Spawn
        int count = em.pendingBurst;
        em.pendingBurst = 0;
        if (em.emitting && em.rate > 0.0f) {
            em.emitAccumulator += em.rate * dt;
            const int n = int(em.emitAccumulator);
            em.emitAccumulator -= float(n);
            count += n;
        }
        count = std::min(count, std::max(0, em.maxParticles - int(em.particles.size())));
        for (int i = 0; i < count; ++i) Spawn(em, t.world);
    }
}

void Particles::Submit(World& world, const glm::vec3& cameraPos) {
    static std::vector<ParticleInstance> batch;
    static std::vector<std::pair<float, std::size_t>> order;
    for (auto [e, t, em] : world.Registry().view<TransformComponent, ParticleEmitterComponent>().each()) {
        if (em.particles.empty()) continue;
        const bool alpha = em.blend == ParticleEmitterComponent::Blend::Alpha;
        // Alpha-blended particles must be drawn back to front.
        order.clear();
        for (std::size_t i = 0; i < em.particles.size(); ++i) {
            const glm::vec3 d = em.particles[i].position - cameraPos;
            order.emplace_back(alpha ? -glm::dot(d, d) : 0.0f, i);
        }
        if (alpha) std::sort(order.begin(), order.end());

        batch.clear();
        glm::vec3 center(0.0f);
        const float shape = float(int(em.shape));
        for (auto [key, i] : order) {
            const auto& p = em.particles[i];
            const float a = std::clamp(p.age / p.life, 0.0f, 1.0f);
            const float size = glm::mix(em.sizeStart, em.sizeEnd, a) * p.size;
            glm::vec4 color = glm::mix(em.colorStart, em.colorEnd, a);
            color = glm::vec4(glm::vec3(color) * em.intensity, color.a);
            batch.push_back({glm::vec4(p.position, size), color, glm::vec4(p.velocity, em.stretch),
                             glm::vec4(p.rotation, shape, p.seed, 0.0f)});
            center += p.position;
        }
        center /= float(em.particles.size());
        Renderer::SubmitParticles(batch.data(), batch.size(), !alpha, glm::length(center - cameraPos));
    }
}

std::size_t Particles::LiveCount(World& world) {
    std::size_t n = 0;
    for (auto [e, em] : world.Registry().view<ParticleEmitterComponent>().each()) n += em.particles.size();
    return n;
}

} // namespace ember
