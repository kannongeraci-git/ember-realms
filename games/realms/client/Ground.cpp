#include "Ground.h"

#include "../shared/Shared.h"

#include <glm/gtc/constants.hpp>

#include <cmath>

using namespace ember;

namespace realms::client {

Entity AddSeamlessGround(World& world, const std::vector<HexPatch>& patches, const char* tilePath) {
    auto tile = Assets::LoadModel(tilePath);
    if (patches.empty() || !tile || tile->materials.empty()) return {};
    constexpr float kLift = 0.006f;                 // just over the tiles' tops
    const glm::vec2 grassUv(0.0833f, 0.5762f);      // where the tiles' grass sits in the KayKit texture
    const float radius = Zone::kHexWidth / std::sqrt(3.0f); // centre to corner
    const float inner = radius * 0.9f;              // the tiles' flat tops reach 95% of the way out
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    vertices.reserve(patches.size() * 7);
    indices.reserve(patches.size() * 18);
    auto corner = [&](const HexPatch& p, int k, float r) { // corner k lies between edge k-1 and edge k
        const float a = glm::radians(60.0f * float(k) - 30.0f);
        return glm::vec3(p.centre.x + std::cos(a) * r, kLift, p.centre.y + std::sin(a) * r);
    };
    auto add = [&](glm::vec3 position) {
        vertices.push_back({position, up, grassUv, glm::vec4(1.0f, 0.0f, 0.0f, 1.0f)});
        return std::uint32_t(vertices.size() - 1);
    };
    for (const HexPatch& p : patches) {
        if (p.whole) {
            const std::uint32_t centre = add({p.centre.x, kLift, p.centre.y});
            std::uint32_t ring[6];
            for (int k = 0; k < 6; ++k) ring[k] = add(corner(p, k, radius));
            for (int k = 0; k < 6; ++k) indices.insert(indices.end(), {centre, ring[(k + 1) % 6], ring[k]});
            continue;
        }
        for (int e = 0; e < 6; ++e) { // the rim along each edge, with a gap where a road or the river crosses it
            const float gap = (p.riverEdges & (1 << e)) ? 0.86f : (p.roadEdges & (1 << e)) ? 0.5f : 0.0f;
            const glm::vec3 i0 = corner(p, e, inner), o0 = corner(p, e, radius), o1 = corner(p, e + 1, radius), i1 = corner(p, e + 1, inner);
            const auto strip = [&](float t0, float t1) {
                const std::uint32_t a = add(glm::mix(i0, i1, t0)), b = add(glm::mix(o0, o1, t0)), c = add(glm::mix(o0, o1, t1)), d = add(glm::mix(i0, i1, t1));
                indices.insert(indices.end(), {a, c, b, a, d, c});
            };
            if (gap <= 0.0f) strip(0.0f, 1.0f);
            else strip(0.0f, 0.5f - gap * 0.5f), strip(0.5f + gap * 0.5f, 1.0f);
        }
    }
    Entity e = world.CreateEntity("SeamlessGround");
    e.Add<MeshRendererComponent>(MeshRendererComponent{std::make_shared<Mesh>(std::move(vertices), indices), tile->materials[0], true});
    return e;
}

Entity AddRoundLake(World& world, const std::vector<glm::vec2>& hexes, const char* tilePath) {
    auto tile = Assets::LoadModel(tilePath);
    if (hexes.empty() || !tile || tile->materials.empty()) return {};
    const glm::vec2 grassUv(0.0833f, 0.5762f), waterUv(0.1972f, 0.3668f); // in the KayKit texture
    constexpr float kLift = 0.006f, kWater = -0.8f;                        // the water tiles' surface
    const float radius = Zone::kHexWidth / std::sqrt(3.0f);
    glm::vec2 middle(0.0f);
    for (glm::vec2 h : hexes) middle += h;
    middle /= float(hexes.size());
    // The lake's outline: the hex edges with no lake hex on their other side, cut into short pieces.
    struct Piece {
        glm::vec2 a, b;
    };
    std::vector<Piece> outline;
    float shore = 1e9f;
    for (glm::vec2 h : hexes)
        for (int e = 0; e < 6; ++e) {
            const float mid = glm::radians(60.0f * float(e));
            const glm::vec2 across = h + glm::vec2(std::cos(mid), std::sin(mid)) * Zone::kHexWidth;
            bool inside = false;
            for (glm::vec2 o : hexes) inside |= glm::distance(o, across) < 0.5f;
            if (inside) continue;
            const float a0 = glm::radians(60.0f * float(e) - 30.0f), a1 = glm::radians(60.0f * float(e) + 30.0f);
            const glm::vec2 c0 = h + glm::vec2(std::cos(a0), std::sin(a0)) * radius, c1 = h + glm::vec2(std::cos(a1), std::sin(a1)) * radius;
            constexpr int kCuts = 8;
            for (int n = 0; n < kCuts; ++n) {
                outline.push_back({glm::mix(c0, c1, float(n) / kCuts), glm::mix(c0, c1, float(n + 1) / kCuts)});
                shore = std::min(shore, glm::distance(outline.back().a, middle));
            }
        }
    shore *= 0.94f; // the round shore fits inside the hexes' outline
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    const auto add = [&](glm::vec3 p, glm::vec3 n, glm::vec2 uv) {
        vertices.push_back({p, n, uv, glm::vec4(1.0f, 0.0f, 0.0f, 1.0f)});
        return std::uint32_t(vertices.size() - 1);
    };
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    const auto flat = [&](glm::vec2 a, glm::vec2 b, glm::vec2 c, float y, glm::vec2 uv) { // a triangle facing up
        if ((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x) > 0.0f) std::swap(b, c);
        const std::uint32_t i = add({a.x, y, a.y}, up, uv);
        add({b.x, y, b.y}, up, uv);
        add({c.x, y, c.y}, up, uv);
        indices.insert(indices.end(), {i, i + 1, i + 2});
    };
    const auto onShore = [&](glm::vec2 p) { return middle + glm::normalize(p - middle) * shore; };
    for (const Piece& piece : outline) { // grass from the hexes' outline in to the round shore
        flat(onShore(piece.a), piece.a, piece.b, kLift, grassUv);
        flat(onShore(piece.a), piece.b, onShore(piece.b), kLift, grassUv);
    }
    constexpr int kSides = 72;
    for (int n = 0; n < kSides; ++n) {
        const float a0 = float(n) / kSides * glm::two_pi<float>(), a1 = float(n + 1) / kSides * glm::two_pi<float>();
        const glm::vec2 d0(std::cos(a0), std::sin(a0)), d1(std::cos(a1), std::sin(a1));
        const glm::vec2 p0 = middle + d0 * shore, p1 = middle + d1 * shore;
        flat(middle, p0, p1, kWater, waterUv); // the water
        // the bank, facing the water (drawn from both sides)
        const std::uint32_t i = add({p0.x, kLift, p0.y}, {-d0.x, 0.0f, -d0.y}, grassUv);
        add({p1.x, kLift, p1.y}, {-d1.x, 0.0f, -d1.y}, grassUv);
        add({p1.x, kWater - 0.1f, p1.y}, {-d1.x, 0.0f, -d1.y}, grassUv);
        add({p0.x, kWater - 0.1f, p0.y}, {-d0.x, 0.0f, -d0.y}, grassUv);
        indices.insert(indices.end(), {i, i + 1, i + 2, i, i + 2, i + 3, i, i + 2, i + 1, i, i + 3, i + 2});
    }
    Entity e = world.CreateEntity("Lake");
    e.Add<MeshRendererComponent>(MeshRendererComponent{std::make_shared<Mesh>(std::move(vertices), indices), tile->materials[0], true});
    return e;
}

namespace {
struct ShardBuilder {
    std::vector<Vertex> v;
    std::vector<std::uint32_t> idx;
    void Tri(glm::vec3 a, glm::vec3 b, glm::vec3 c) { // flat-shaded: faceted ice
        glm::vec3 n = glm::cross(b - a, c - a);
        const float len = glm::length(n);
        if (len < 1e-8f) return;
        n /= len;
        const auto base = std::uint32_t(v.size());
        for (const glm::vec3& p : {a, b, c}) v.push_back({p, n, glm::vec2(0.5f), glm::vec4(1.0f, 0.0f, 0.0f, 1.0f)});
        idx.insert(idx.end(), {base, base + 1, base + 2});
    }
    // A crystal: a ragged n-sided column narrowing to a shoulder, then a point; leaning by `lean` (metres at the top).
    void Shard(glm::vec2 at, float radius, float height, glm::vec2 lean, std::uint32_t& seed) {
        const auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return float(seed >> 8) / float(1u << 24); };
        const int sides = 5 + int(rnd() * 3.0f);
        const float shoulder = 0.62f + 0.22f * rnd(), spin = rnd() * 6.283f;
        std::vector<glm::vec3> base(static_cast<std::size_t>(sides)), mid(static_cast<std::size_t>(sides));
        for (int k = 0; k < sides; ++k) {
            const float a = spin + glm::two_pi<float>() * (float(k) + 0.3f * rnd()) / float(sides);
            const float r = radius * (0.75f + 0.35f * rnd());
            const glm::vec2 d(std::cos(a), std::sin(a));
            base[std::size_t(k)] = glm::vec3(at.x + d.x * r, -0.4f, at.y + d.y * r);
            const glm::vec2 m = at + lean * shoulder + d * r * (0.55f + 0.2f * rnd());
            mid[std::size_t(k)] = glm::vec3(m.x, height * shoulder, m.y);
        }
        const glm::vec2 t = at + lean + glm::vec2(rnd() - 0.5f, rnd() - 0.5f) * radius * 0.3f;
        const glm::vec3 tip(t.x, height, t.y);
        for (int k = 0; k < sides; ++k) {
            const std::size_t a = std::size_t(k), b = std::size_t((k + 1) % sides);
            Tri(base[a], mid[b], base[b]);
            Tri(base[a], mid[a], mid[b]);
            Tri(mid[a], tip, mid[b]);
        }
    }
};

MaterialRef IceMaterial(glm::vec3 srgb, float emissive) {
    MaterialRef m = Material::CreateLit("ice");
    m->Set("u_BaseColor", glm::vec4(glm::pow(srgb, glm::vec3(2.2f)), 1.0f));
    m->Set("u_Roughness", 0.22f);
    m->Set("u_Emissive", glm::pow(srgb, glm::vec3(2.2f)) * emissive);
    m->Set("u_RimColor", glm::vec3(0.75f, 0.9f, 1.0f) * 0.6f);
    return m;
}
} // namespace

// The zone's edge. The valley: the Frostwall, a wall of ice on snow. The Darkwood: the Blackthorn, a thicket of
// black thorns on bare dark earth (the same shapes, thin and tall, rough and unlit).
// The Sunscar: the Burning Rim, red sandstone spires on sand.
Entity AddFrostwall(World& world, const Zone& zone) {
    const bool thorns = zone.Which() == Realm::Darkwood, sand = zone.Which() == Realm::Sunscar;
    Entity root = world.CreateEntity(thorns ? "Blackthorn" : sand ? "Burning Rim" : "Frostwall");
    // --- snow on every ice hex ---
    {
        std::vector<Vertex> v;
        std::vector<std::uint32_t> idx;
        const float radius = Zone::kHexWidth / std::sqrt(3.0f) * 1.02f;
        const glm::vec3 up(0.0f, 1.0f, 0.0f);
        for (int r = 0; r < Zone::kRows; ++r)
            for (int c = 0; c < Zone::kCols; ++c) {
                if (!zone.IsIce({c, r})) continue;
                const glm::vec2 p = zone.HexCenter(c, r);
                const auto centre = std::uint32_t(v.size());
                v.push_back({{p.x, 0.02f, p.y}, up, glm::vec2(0.5f), glm::vec4(1.0f, 0.0f, 0.0f, 1.0f)});
                for (int k = 0; k < 6; ++k) {
                    const float a = glm::radians(60.0f * float(k) - 30.0f);
                    v.push_back({{p.x + std::cos(a) * radius, 0.02f, p.y + std::sin(a) * radius}, up, glm::vec2(0.5f), glm::vec4(1.0f, 0.0f, 0.0f, 1.0f)});
                }
                for (int k = 0; k < 6; ++k) idx.insert(idx.end(), {centre, centre + 1 + std::uint32_t((k + 1) % 6), centre + 1 + std::uint32_t(k)});
            }
        if (!idx.empty()) {
            MaterialRef snow = Material::CreateLit("snow");
            snow->Set("u_BaseColor", glm::vec4(glm::pow(thorns ? glm::vec3(0.16f, 0.13f, 0.1f) : sand ? glm::vec3(0.86f, 0.68f, 0.45f) : glm::vec3(0.9f, 0.94f, 0.98f), glm::vec3(2.2f)), 1.0f));
            snow->Set("u_Roughness", 0.9f);
            Entity e = world.CreateEntity("Snow", root);
            e.Add<MeshRendererComponent>(MeshRendererComponent{std::make_shared<Mesh>(std::move(v), idx), snow, true});
        }
    }
    // --- the shards: three shades of ice ---
    ShardBuilder shades[3];
    for (int r = 0; r < Zone::kRows; ++r)
        for (int c = 0; c < Zone::kCols; ++c) {
            const HexCoord h{c, r};
            if (!zone.IsIce(h)) continue;
            std::uint32_t seed = std::uint32_t(r * 7919 + c * 104729 + 17);
            const auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return float(seed >> 8) / float(1u << 24); };
            const glm::vec2 p = zone.HexCenter(h);
            const glm::vec2 out = glm::length(p) > 1.0f ? glm::normalize(p) : glm::vec2(1.0f, 0.0f);
            // how far into the ice: 0 on the wall itself, more beyond
            int depth = 3;
            for (int d = 0; d < 6 && depth > 0; ++d) {
                const HexCoord nb = Zone::Neighbor(h, d);
                if (zone.IsIceWall(h)) depth = 0;
                else if (Zone::InGrid(nb) && zone.IsIceWall(nb)) depth = std::min(depth, 1);
            }
            const int count = (depth == 0 ? 4 : depth == 1 ? 3 : (rnd() < 0.45f ? 1 : 0)) * (thorns ? 3 : 1);
            for (int k = 0; k < count; ++k) {
                const glm::vec2 at = p + glm::vec2(rnd() - 0.5f, rnd() - 0.5f) * (Zone::kHexWidth * 0.8f) + out * (depth == 0 ? 1.2f : 0.0f);
                const float height = (depth == 0 ? 6.0f + 8.0f * rnd() : depth == 1 ? 4.0f + 7.0f * rnd() : 2.0f + 4.0f * rnd()) * (sand ? 0.85f : 1.0f);
                const float radius = ((depth == 0 ? 1.6f : 1.3f) + 1.2f * rnd()) * (thorns ? 0.28f : sand ? 1.25f : 1.0f);
                const glm::vec2 lean = out * height * (sand ? 0.03f : 0.05f + 0.12f * rnd()) + glm::vec2(rnd() - 0.5f, rnd() - 0.5f) * height * (thorns ? 0.45f : 0.08f);
                shades[int(rnd() * 3.0f) % 3].Shard(at, radius, height, lean, seed);
            }
        }
    const glm::vec3 ice[3] = {{0.62f, 0.82f, 0.95f}, {0.78f, 0.9f, 0.98f}, {0.48f, 0.7f, 0.9f}};
    const glm::vec3 bark[3] = {{0.13f, 0.1f, 0.09f}, {0.2f, 0.15f, 0.12f}, {0.09f, 0.1f, 0.08f}};
    const glm::vec3 stone[3] = {{0.74f, 0.45f, 0.29f}, {0.66f, 0.39f, 0.25f}, {0.8f, 0.54f, 0.35f}};
    for (int i = 0; i < 3; ++i) {
        if (shades[i].idx.empty()) continue;
        Entity e = world.CreateEntity(thorns ? "Thorns" : sand ? "Sandstone" : "Ice", root);
        MaterialRef m = IceMaterial(thorns ? bark[i] : sand ? stone[i] : ice[i], thorns || sand ? 0.0f : 0.12f);
        if (thorns) m->Set("u_Roughness", 0.9f), m->Set("u_RimColor", glm::vec3(0.25f, 0.35f, 0.2f) * 0.4f);
        if (sand) m->Set("u_Roughness", 0.92f), m->Set("u_RimColor", glm::vec3(1.0f, 0.75f, 0.45f) * 0.25f);
        e.Add<MeshRendererComponent>(MeshRendererComponent{std::make_shared<Mesh>(std::move(shades[i].v), shades[i].idx), std::move(m), true});
    }
    return root;
}

} // namespace realms::client
