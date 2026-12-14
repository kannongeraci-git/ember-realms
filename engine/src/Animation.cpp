#include "ember/Animation.h"
#include "ember/World.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace ember {

namespace {

glm::quat ToQuat(const glm::vec4& v) { return glm::quat(v.w, v.x, v.y, v.z); }

// Shortest-path normalised lerp: cheap, and plenty accurate between nearby poses.
glm::quat Nlerp(const glm::quat& a, glm::quat b, float t) {
    if (glm::dot(a, b) < 0.0f) b = -b;
    return glm::normalize(glm::quat(glm::mix(a.w, b.w, t), glm::mix(a.x, b.x, t), glm::mix(a.y, b.y, t),
                                    glm::mix(a.z, b.z, t)));
}

void BlendPose(std::vector<Transform>& a, const std::vector<Transform>& b, float t) {
    for (std::size_t i = 0; i < a.size() && i < b.size(); ++i) {
        a[i].position = glm::mix(a[i].position, b[i].position, t);
        a[i].rotation = Nlerp(a[i].rotation, b[i].rotation, t);
        a[i].scale = glm::mix(a[i].scale, b[i].scale, t);
    }
}

float Wrap(float t, float duration) {
    if (duration <= 0.0f) return 0.0f;
    t = std::fmod(t, duration);
    return t < 0.0f ? t + duration : t;
}

// Which nodes any clip animates, and which of those are "root motion" nodes (no animated ancestor).
void PrepareMasks(AnimatorComponent& a, std::vector<char>& animated, std::vector<char>& rootMotion,
                  const std::vector<int>& parents) {
    const std::size_t n = a.restPose.size();
    animated.assign(n, 0);
    std::vector<char> translated(n, 0);
    for (const auto& clip : a.clips)
        for (const auto& ch : clip->channels)
            if (ch.node >= 0 && std::size_t(ch.node) < n) {
                animated[std::size_t(ch.node)] = 1;
                if (ch.path == AnimationChannel::Path::Translation) translated[std::size_t(ch.node)] = 1;
            }
    rootMotion.assign(n, 0);
    for (std::size_t i = 0; i < n; ++i) {
        if (!translated[i]) continue;
        bool hasAnimatedAncestor = false;
        for (int p = parents.empty() ? -1 : parents[i]; p >= 0; p = parents[std::size_t(p)])
            if (animated[std::size_t(p)]) {
                hasAnimatedAncestor = true;
                break;
            }
        rootMotion[i] = !hasAnimatedAncestor;
    }
}

} // namespace

// --------------------------------------------------------------------------------------------
int AnimatorComponent::FindClip(std::string_view name) const {
    for (std::size_t i = 0; i < clips.size(); ++i)
        if (clips[i]->name == name) return int(i);
    return -1;
}

void AnimatorComponent::Play(std::string_view name, float fadeSeconds) {
    const int index = FindClip(name);
    if (index < 0) return;
    if (m_mode == Mode::Clip && index == m_current) return;
    m_fromPose = m_pose;
    m_fadeDuration = fadeSeconds;
    m_fade = (fadeSeconds > 0.0f && !m_pose.empty()) ? fadeSeconds : 0.0f;
    m_mode = Mode::Clip;
    m_current = index;
    m_currentName = clips[std::size_t(index)]->name;
    m_time = 0.0f;
    clip = m_currentName;
}

void AnimatorComponent::UseBlendSpace(float fadeSeconds) {
    if (m_mode == Mode::BlendSpace || blendSpace.empty()) return;
    m_fromPose = m_pose;
    m_fadeDuration = fadeSeconds;
    m_fade = (fadeSeconds > 0.0f && !m_pose.empty()) ? fadeSeconds : 0.0f;
    m_mode = Mode::BlendSpace;
    m_currentName = "(blend space)";
}

// --------------------------------------------------------------------------------------------
void Animation::Sample(const AnimationClip& clip, float time, std::vector<Transform>& pose) {
    for (const AnimationChannel& ch : clip.channels) {
        if (ch.node < 0 || std::size_t(ch.node) >= pose.size() || ch.times.empty()) continue;
        // Find the keyframes around `time`.
        const auto it = std::upper_bound(ch.times.begin(), ch.times.end(), time);
        std::size_t i1 = std::size_t(it - ch.times.begin());
        std::size_t i0 = i1 == 0 ? 0 : i1 - 1;
        if (i1 >= ch.times.size()) i1 = ch.times.size() - 1;
        float t = 0.0f;
        if (i1 != i0 && ch.interpolation == AnimationChannel::Interpolation::Linear) {
            const float span = ch.times[i1] - ch.times[i0];
            t = span > 0.0f ? std::clamp((time - ch.times[i0]) / span, 0.0f, 1.0f) : 0.0f;
        }
        Transform& out = pose[std::size_t(ch.node)];
        const glm::vec4& a = ch.values[i0];
        const glm::vec4& b = ch.values[i1];
        switch (ch.path) {
            case AnimationChannel::Path::Translation: out.position = glm::mix(glm::vec3(a), glm::vec3(b), t); break;
            case AnimationChannel::Path::Scale: out.scale = glm::mix(glm::vec3(a), glm::vec3(b), t); break;
            case AnimationChannel::Path::Rotation: out.rotation = glm::slerp(ToQuat(a), ToQuat(b), t); break;
        }
    }
}

void Animation::Update(World& world, float dt) {
    auto& reg = world.Registry();
    for (auto [e, a] : reg.view<AnimatorComponent>().each()) {
        if (a.clips.empty() || a.restPose.empty()) continue;
        const std::size_t n = a.restPose.size();

        // Masks are computed once per animator (they depend only on the clips and the hierarchy).
        static thread_local std::vector<int> parents;
        auto& masks = reg.get_or_emplace<AnimatorMasks>(e);
        if (masks.animated.size() != n) {
            parents.assign(n, -1);
            for (std::size_t i = 0; i < n; ++i) {
                const entt::entity ne = a.nodes[i];
                if (ne == entt::null || !reg.valid(ne)) continue;
                if (const auto* p = reg.try_get<ParentComponent>(ne))
                    for (std::size_t j = 0; j < n; ++j)
                        if (a.nodes[j] == p->parent) parents[i] = int(j);
            }
            PrepareMasks(a, masks.animated, masks.rootMotion, parents);
            // Rest orientation of each node's parent, in model space (for in-place root motion).
            std::vector<glm::quat> modelRot(n, glm::quat(1, 0, 0, 0));
            std::vector<char> done(n, 0);
            auto resolve = [&](auto& self, std::size_t i) -> glm::quat {
                if (done[i]) return modelRot[i];
                const glm::quat parent = parents[i] >= 0 ? self(self, std::size_t(parents[i])) : glm::quat(1, 0, 0, 0);
                modelRot[i] = parent * a.restPose[i].rotation;
                done[i] = 1;
                return modelRot[i];
            };
            masks.parentRotation.assign(n, glm::quat(1, 0, 0, 0));
            for (std::size_t i = 0; i < n; ++i)
                masks.parentRotation[i] = parents[i] >= 0 ? resolve(resolve, std::size_t(parents[i])) : glm::quat(1, 0, 0, 0);
        }

        if (!a.m_started) {
            a.m_started = true;
            if (a.m_mode == AnimatorComponent::Mode::Clip) {
                int index = a.clip.empty() ? -1 : a.FindClip(a.clip);
                if (index < 0) index = 0;
                a.m_current = index;
                a.m_currentName = a.clips[std::size_t(index)]->name;
            }
        }

        const float step = a.playing ? dt * a.speed : 0.0f;
        std::vector<Transform> pose = a.restPose;
        a.weights.clear();

        if (a.m_mode == AnimatorComponent::Mode::BlendSpace && !a.blendSpace.empty()) {
            // Find the two points around the parameter.
            const auto& bs = a.blendSpace;
            std::size_t hi = 0;
            while (hi < bs.size() && bs[hi].value < a.blendParameter) ++hi;
            int ia, ib;
            float t;
            if (hi == 0) {
                ia = ib = a.FindClip(bs.front().clip);
                t = 0.0f;
            } else if (hi >= bs.size()) {
                ia = ib = a.FindClip(bs.back().clip);
                t = 0.0f;
            } else {
                ia = a.FindClip(bs[hi - 1].clip);
                ib = a.FindClip(bs[hi].clip);
                const float span = bs[hi].value - bs[hi - 1].value;
                t = span > 0.0f ? (a.blendParameter - bs[hi - 1].value) / span : 0.0f;
            }
            if (ia < 0) ia = ib;
            if (ib < 0) ib = ia;
            if (ia >= 0) {
                const AnimationClip& ca = *a.clips[std::size_t(ia)];
                const AnimationClip& cb = *a.clips[std::size_t(ib)];
                // Both clips advance through their cycles at the same *fraction*, so feet stay in step.
                const float cycle = glm::mix(ca.duration, cb.duration, t);
                if (cycle > 0.0f) a.m_phase += step / cycle;
                a.m_phase -= std::floor(a.m_phase);
                Animation::Sample(ca, a.m_phase * ca.duration, pose);
                if (ib != ia && t > 0.0f) {
                    std::vector<Transform> other = a.restPose;
                    Animation::Sample(cb, a.m_phase * cb.duration, other);
                    BlendPose(pose, other, t);
                }
                a.weights.emplace_back(ca.name, ib == ia ? 1.0f : 1.0f - t);
                if (ib != ia) a.weights.emplace_back(cb.name, t);
            }
        } else if (a.m_current >= 0 && std::size_t(a.m_current) < a.clips.size()) {
            const AnimationClip& c = *a.clips[std::size_t(a.m_current)];
            a.m_time += step;
            if (a.loop) a.m_time = Wrap(a.m_time, c.duration);
            else a.m_time = std::clamp(a.m_time, 0.0f, c.duration);
            a.m_phase = c.duration > 0.0f ? a.m_time / c.duration : 0.0f;
            Animation::Sample(c, a.m_time, pose);
            a.weights.emplace_back(c.name, 1.0f);
        }

        if (a.inPlace)
            for (std::size_t i = 0; i < n; ++i)
                if (masks.rootMotion[i]) {
                    // Keep the vertical bob, drop horizontal travel - measured in model space, since the
                    // root bone's own axes are often rotated (glTF exporters love a -90 degree X turn).
                    const glm::quat q = masks.parentRotation[i];
                    glm::vec3 delta = q * (pose[i].position - a.restPose[i].position);
                    delta.x = delta.z = 0.0f;
                    pose[i].position = a.restPose[i].position + glm::inverse(q) * delta;
                }

        // Cross-fade out of the pose we were in when the last Play()/UseBlendSpace() happened.
        if (a.m_fade > 0.0f && a.m_fromPose.size() == n && a.m_fadeDuration > 0.0f) {
            const float fromWeight = a.m_fade / a.m_fadeDuration;
            std::vector<Transform> blended = a.m_fromPose;
            BlendPose(blended, pose, 1.0f - fromWeight);
            pose.swap(blended);
            for (auto& w : a.weights) w.second *= 1.0f - fromWeight;
            a.weights.emplace_back("(fading out)", fromWeight);
            a.m_fade -= dt;
        }

        for (std::size_t i = 0; i < n; ++i) {
            if (!masks.animated[i]) continue;
            const entt::entity ne = a.nodes[i];
            if (ne == entt::null || !reg.valid(ne)) continue;
            if (auto* t = reg.try_get<TransformComponent>(ne)) t->local = pose[i];
        }
        a.m_pose = std::move(pose);
    }
}

void Animation::UpdateSkins(World& world) {
    auto& reg = world.Registry();
    for (auto [e, t, skin] : reg.view<TransformComponent, SkinComponent>().each()) {
        const std::size_t n = std::min<std::size_t>(skin.joints.size(), kMaxBones);
        skin.palette.resize(n);
        const glm::mat4 meshInverse = glm::inverse(t.world);
        for (std::size_t i = 0; i < n; ++i) {
            const auto* jt = reg.valid(skin.joints[i]) ? reg.try_get<TransformComponent>(skin.joints[i]) : nullptr;
            skin.palette[i] = jt ? meshInverse * jt->world * skin.inverseBind[i] : glm::mat4(1.0f);
        }
    }
}

} // namespace ember
