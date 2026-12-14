#include "Characters.h"
#include "../shared/Battle.h"

#include <glm/gtc/constants.hpp>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <vector>

using namespace ember;

namespace realms::client {

namespace {
const char* kClassModel[] = {"assets/characters/Knight.glb", "assets/characters/Barbarian.glb", "assets/characters/Mage.glb",
                             "assets/characters/Rogue.glb", "assets/characters/Archer.glb"};
// The masculine heroes: the blank-faced clay template (tools/hero/build_mannequin.py), rigged with the same
// bones and animations as the KayKit models and carrying the class's weapons under the same names.
// [body][class]: the masculine and the feminine templates.
const char* kHeroModel[2][5] = {{"assets/heroes/Male_Knight.glb", "assets/heroes/Male_Barbarian.glb", "assets/heroes/Male_Mage.glb",
                                 "assets/heroes/Male_Rogue.glb", "assets/heroes/Male_Archer.glb"},
                                {"assets/heroes/Female_Knight.glb", "assets/heroes/Female_Barbarian.glb", "assets/heroes/Female_Mage.glb",
                                 "assets/heroes/Female_Rogue.glb", "assets/heroes/Female_Archer.glb"}};
// Each class shows one loadout; the rest of the kit is hidden. A class may have several styles to pick from.
struct Style {
    const char* name;
    std::vector<std::string> hidden;
};
const std::vector<Style> kStyles[] = {
    {{"Round shield", {"1H_Sword_Offhand", "2H_Sword", "Badge_Shield", "Rectangle_Shield", "Spike_Shield"}},
     {"Badge shield", {"1H_Sword_Offhand", "2H_Sword", "Round_Shield", "Rectangle_Shield", "Spike_Shield"}},
     {"Tower shield", {"1H_Sword_Offhand", "2H_Sword", "Round_Shield", "Badge_Shield", "Spike_Shield"}},
     {"Spiked shield", {"1H_Sword_Offhand", "2H_Sword", "Round_Shield", "Badge_Shield", "Rectangle_Shield"}}},
    {{"Great axe", {"1H_Axe_Offhand", "Barbarian_Round_Shield", "1H_Axe", "Mug"}}},
    {{"Staff", {"Spellbook", "Spellbook_open", "1H_Wand"}}, {"Wand and spellbook", {"Spellbook", "2H_Staff"}}},
    {{"Twin knives", {"1H_Crossbow", "2H_Crossbow", "Throwable"}}},
    {{"Crossbow", {"Knife", "Knife_Offhand", "1H_Crossbow", "Throwable"}}}, // the Archer keeps the big crossbow
};
const char* kHat[] = {"Knight_Helmet", "Barbarian_Hat", "Mage_Hat", nullptr, nullptr};
const char* kHatName[] = {"Helmet", "Horned hat", "Wizard hat", "", ""};
const char* kCape[] = {"Knight_Cape", "Barbarian_Cape", "Mage_Cape", "Rogue_Cape", "Rogue_Cape"};

const char* kMonsterModel[] = {"assets/skeletons/Warrior.glb", "assets/skeletons/Minion.glb", "assets/skeletons/Rogue.glb",
                               "assets/skeletons/Mage.glb", "assets/creatures/Wolf.glb", "assets/creatures/Spider.glb",
                               "assets/creatures/Scorpion.glb", "assets/skeletons/Warrior.glb"}; // (the mummy: a warrior, bound in linen)
// What each skeleton holds: {right hand, left hand}
const char* kMonsterWeapons[][2] = {{"assets/skeletons/Skeleton_Blade.gltf", "assets/skeletons/Skeleton_Shield_Small_A.gltf"},
                                    {"assets/skeletons/Skeleton_Axe.gltf", nullptr},
                                    {"assets/skeletons/Skeleton_Blade.gltf", "assets/skeletons/Skeleton_Blade.gltf"},
                                    {"assets/skeletons/Skeleton_Staff.gltf", nullptr},
                                    {nullptr, nullptr}, // (the wolf: its teeth)
                                    {nullptr, nullptr},  // (the spider: its fangs)
                                    {nullptr, nullptr},  // (the scorpion: claws and sting)
                                    {nullptr, nullptr}}; // (the mummy: its bare, bound hands)

// `tall` > 0: scaled to that height by its bounds; otherwise kept at its own size (already in metres).
Entity Spawn(World& world, const char* file, float tall, Entity parent) {
    auto model = Assets::LoadModel(file);
    if (!model) return {};
    Entity e = world.Instantiate(*model, "Model", parent);
    const float height = model->boundsMax.y - model->boundsMin.y;
    e.Local().scale = glm::vec3(tall > 0.0f && height > 0.1f ? tall / height : 1.0f);
    e.Local().rotation = Yaw(glm::pi<float>()); // KayKit characters face +Z; Ember's forward is -Z
    return e;
}
} // namespace

void SetRim(Entity e, glm::vec3 color) {
    if (auto* mr = e.TryGet<MeshRendererComponent>())
        if (mr->material) mr->material->Set("u_RimColor", color);
    for (Entity c : e.Children()) SetRim(c, color);
}

bool HasHat(CharacterClass cls) { return kHat[int(cls)] != nullptr; }
const char* HatName(CharacterClass cls) { return kHatName[int(cls)]; }
int StyleCount(CharacterClass cls) { return int(kStyles[int(cls)].size()); }
const char* StyleName(CharacterClass cls, int style) { return kStyles[int(cls)][std::size_t(style % StyleCount(cls))].name; }

// ------------------------------------------------------------------------------------------
// Looks: colours repaint a copy of the class's texture; styles are extra pieces on the head bone.
// ------------------------------------------------------------------------------------------
namespace {
struct Rgb {
    float r, g, b;
};
// (index 0 is "the class's own")
const Rgb kHairColor[] = {{0, 0, 0},       {28, 24, 24},    {74, 48, 32},    {120, 78, 48},  {150, 62, 36},  {205, 100, 40}, {226, 186, 120},
                          {236, 228, 205}, {150, 150, 150}, {240, 240, 240}, {60, 110, 220}, {235, 110, 170}, {70, 170, 90}};
const Rgb kEyeColor[] = {{16, 20, 22}, {92, 58, 36}, {60, 120, 210}, {60, 150, 80}, {120, 130, 140}, {215, 150, 40}, {140, 80, 200}, {200, 40, 40}};
const Rgb kSkinTone[] = {{0, 0, 0},       {250, 218, 196}, {236, 188, 150}, {224, 170, 125}, {198, 150, 105},
                         {170, 120, 82},  {140, 94, 62},   {98, 64, 44},    {66, 44, 34},    {150, 160, 170}}; // (the last: stone grey)
const char* kHead[] = {"Knight_Head", "Barbarian_Head", "Mage_Head", "Rogue_Head", "Rogue_Head_Hooded"};

// Where things sit in the KayKit character textures (u0, v0, u1, v1; v = 0 is the image's top row).
struct Rect {
    float u0, v0, u1, v1;
};
const Rect kSkinRect{0.0f, 0.03f, 0.105f, 0.26f}, kHairRect{0.125f, 0.01f, 0.23f, 0.245f};
Rect EyeRect(CharacterClass cls) { // (the two older models keep their eyes elsewhere)
    return cls == CharacterClass::Knight || cls == CharacterClass::Barbarian ? Rect{0.305f, 0.14f, 0.335f, 0.19f} : Rect{0.283f, 0.085f, 0.32f, 0.12f};
}

struct Atlas {
    int w = 0, h = 0;
    std::vector<std::uint8_t> rgba;
    Rgb hair{120, 90, 60}, skin{244, 185, 148};
    Rgb At(float u, float v) const {
        const int x = std::clamp(int(u * float(w)), 0, w - 1), y = std::clamp(int(v * float(h)), 0, h - 1);
        const std::uint8_t* p = &rgba[std::size_t(y * w + x) * 4];
        return {float(p[0]), float(p[1]), float(p[2])};
    }
};

// The first texture in a .glb, read out of the file (the engine keeps only the copy on the graphics card).
void ReadAtlas(Atlas& a, const char* file) {
    a.w = a.h = 1;
    a.rgba = {255, 255, 255, 255};
    const auto bytes = fs::ReadBytes(file);
    if (!bytes || bytes->size() < 28) return;
    const std::uint8_t* d = bytes->data();
    const auto u32 = [&](std::size_t at) { return std::uint32_t(d[at]) | (std::uint32_t(d[at + 1]) << 8) | (std::uint32_t(d[at + 2]) << 16) | (std::uint32_t(d[at + 3]) << 24); };
    const std::size_t jsonLen = u32(12), binAt = 20 + jsonLen + 8;
    if (binAt > bytes->size()) return;
    try {
        const nlohmann::json g = nlohmann::json::parse(d + 20, d + 20 + jsonLen);
        const auto& view = g["bufferViews"][g["images"][0]["bufferView"].get<std::size_t>()];
        const std::size_t offset = view.value("byteOffset", std::size_t(0)), length = view["byteLength"].get<std::size_t>();
        if (binAt + offset + length > bytes->size()) return;
        int w = 0, h = 0;
        std::vector<std::uint8_t> pixels;
        if (Texture::Decode(std::span(d + binAt + offset, length), w, h, pixels)) a.w = w, a.h = h, a.rgba = std::move(pixels);
    } catch (...) {
    }
}

// The class's own texture.
const Atlas& AtlasOf(CharacterClass cls) {
    static Atlas atlases[int(CharacterClass::Count)];
    Atlas& a = atlases[int(cls)];
    if (a.w) return a;
    ReadAtlas(a, kClassModel[int(cls)]);
    a.hair = a.At(0.17f, 0.09f);
    a.skin = a.At(0.04f, 0.13f);
    return a;
}

// The template's texture: briefs maps above, flat blocks below; skin is the colour of block 0.
const Atlas& TemplateAtlas(int body, CharacterClass cls) {
    static Atlas atlases[2][int(CharacterClass::Count)];
    Atlas& a = atlases[body & 1][int(cls)];
    if (a.w) return a;
    ReadAtlas(a, kHeroModel[body & 1][int(cls)]);
    a.skin = a.At(16.0f / 512.0f, 272.0f / 512.0f);
    return a;
}

float Luma(Rgb c) { return 0.3f * c.r + 0.59f * c.g + 0.11f * c.b; }

// Repaints a rectangle of the texture in a new colour, keeping its light-to-dark shading.
void Repaint(std::vector<std::uint8_t>& px, int w, int h, Rect r, Rgb color, Rgb reference, bool flat) {
    const float ref = std::max(8.0f, Luma(reference));
    for (int y = int(r.v0 * float(h)); y < int(r.v1 * float(h)) && y < h; ++y)
        for (int x = int(r.u0 * float(w)); x < int(r.u1 * float(w)) && x < w; ++x) {
            std::uint8_t* p = &px[std::size_t(y * w + x) * 4];
            const float shade = flat ? 1.0f : std::clamp(Luma({float(p[0]), float(p[1]), float(p[2])}) / ref, 0.45f, 1.5f);
            p[0] = std::uint8_t(std::clamp(color.r * shade, 0.0f, 255.0f));
            p[1] = std::uint8_t(std::clamp(color.g * shade, 0.0f, 255.0f));
            p[2] = std::uint8_t(std::clamp(color.b * shade, 0.0f, 255.0f));
        }
}

Rgb HairRgb(CharacterClass cls, int color) { return color <= 0 || color >= int(std::size(kHairColor)) ? AtlasOf(cls).hair : kHairColor[color]; }
Rgb SkinRgb(CharacterClass cls, int tone) { return tone <= 0 || tone >= int(std::size(kSkinTone)) ? AtlasOf(cls).skin : kSkinTone[tone]; }
glm::vec3 Unit(Rgb c) { return {c.r / 255.0f, c.g / 255.0f, c.b / 255.0f}; }

// A repainted copy of the class's texture (shared by everyone who chose the same colours). `head`: hair and
// eyes too; otherwise only the skin (for legs and arms).
Handle<Texture> Repainted(CharacterClass cls, const look::Parts& p, bool head) {
    // On the Barbarian the sculpted "hair" is his beard and brows: they take the facial hair colour.
    const int hairColor = cls == CharacterClass::Barbarian ? p.beardColor : p.hairColor;
    const bool shaved = p.hair == 5 && cls != CharacterClass::Barbarian;
    const std::string key = std::format("look:{}:{}:{}:{}:{}:{}", int(cls), head ? hairColor : 0, head ? p.eyes : 0, p.skin, head && shaved ? 1 : 0, head ? 1 : 0);
    static std::map<std::string, Handle<Texture>> made;
    if (auto it = made.find(key); it != made.end()) return it->second;
    const Atlas& atlas = AtlasOf(cls);
    std::vector<std::uint8_t> px = atlas.rgba;
    if (p.skin) Repaint(px, atlas.w, atlas.h, kSkinRect, SkinRgb(cls, p.skin), atlas.skin, false);
    if (head) {
        if (shaved) Repaint(px, atlas.w, atlas.h, kHairRect, SkinRgb(cls, p.skin), atlas.hair, false);
        else if (hairColor) Repaint(px, atlas.w, atlas.h, kHairRect, HairRgb(cls, hairColor), atlas.hair, false);
        if (p.eyes) Repaint(px, atlas.w, atlas.h, EyeRect(cls), kEyeColor[p.eyes % int(std::size(kEyeColor))], {16, 16, 16}, true);
    }
    // Half size is plenty for flat colours (and fifty differently coloured heroes still fit in memory).
    int w = atlas.w, h = atlas.h;
    if (w >= 512 && h >= 512 && w % 2 == 0 && h % 2 == 0) {
        std::vector<std::uint8_t> half(std::size_t(w / 2) * std::size_t(h / 2) * 4);
        for (int y = 0; y < h / 2; ++y)
            for (int x = 0; x < w / 2; ++x)
                for (int c = 0; c < 4; ++c) {
                    const auto at = [&](int xx, int yy) { return int(px[std::size_t(yy * w + xx) * 4 + std::size_t(c)]); };
                    half[std::size_t(y * (w / 2) + x) * 4 + std::size_t(c)] = std::uint8_t((at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) + at(2 * x + 1, 2 * y + 1)) / 4);
                }
        px = std::move(half), w /= 2, h /= 2;
    }
    TextureDesc desc;
    desc.flipVertically = false; // glTF: v = 0 is the top row
    const Handle<Texture> texture = Assets::AddTexture(key, Texture::FromRGBA(w, h, px.data(), desc, key));
    made[key] = texture;
    return texture;
}

// The template's texture with its skin in another colour: every pixel of exactly the template's skin colour.
Handle<Texture> TemplateSkin(int body, CharacterClass cls, Rgb to) {
    const std::string key = std::format("hero-skin:{}:{}:{}:{}:{}", body, int(cls), int(to.r), int(to.g), int(to.b));
    static std::map<std::string, Handle<Texture>> made;
    if (auto it = made.find(key); it != made.end()) return it->second;
    const Atlas& atlas = TemplateAtlas(body, cls);
    std::vector<std::uint8_t> px = atlas.rgba;
    const Rgb from = atlas.skin;
    for (std::size_t i = 0; i + 3 < px.size(); i += 4)
        if (px[i] == std::uint8_t(from.r) && px[i + 1] == std::uint8_t(from.g) && px[i + 2] == std::uint8_t(from.b))
            px[i] = std::uint8_t(to.r), px[i + 1] = std::uint8_t(to.g), px[i + 2] = std::uint8_t(to.b);
    TextureDesc desc;
    desc.flipVertically = false;
    const Handle<Texture> texture = Assets::AddTexture(key, Texture::FromRGBA(atlas.w, atlas.h, px.data(), desc, key));
    made[key] = texture;
    return texture;
}

// Low-poly shapes the extra pieces are made of (each is stretched into place by its entity's transform).
std::shared_ptr<Mesh> BallMesh() {
    static std::shared_ptr<Mesh> mesh;
    if (mesh) return mesh;
    std::vector<Vertex> v;
    std::vector<std::uint32_t> idx;
    const int seg = 10, rings = 6;
    for (int r = 0; r <= rings; ++r)
        for (int s = 0; s <= seg; ++s) {
            const float phi = glm::pi<float>() * float(r) / float(rings), th = glm::two_pi<float>() * float(s) / float(seg);
            const glm::vec3 n(std::sin(phi) * std::cos(th), std::cos(phi), std::sin(phi) * std::sin(th));
            v.push_back({n, n, {0.5f, 0.5f}, glm::vec4(0.0f)});
        }
    for (int r = 0; r < rings; ++r)
        for (int s = 0; s < seg; ++s) {
            const std::uint32_t a = std::uint32_t(r * (seg + 1) + s), b = a + std::uint32_t(seg + 1);
            idx.insert(idx.end(), {a, a + 1, b, a + 1, b + 1, b});
        }
    return mesh = std::make_shared<Mesh>(v, idx);
}
std::shared_ptr<Mesh> ConeMesh() { // base at y = 0 (radius 1), tip at y = 1
    static std::shared_ptr<Mesh> mesh;
    if (mesh) return mesh;
    std::vector<Vertex> v;
    std::vector<std::uint32_t> idx;
    const int seg = 8;
    for (int s = 0; s <= seg; ++s) {
        const float th = glm::two_pi<float>() * float(s) / float(seg);
        const glm::vec3 n = glm::normalize(glm::vec3(std::cos(th), 0.5f, std::sin(th)));
        v.push_back({{std::cos(th), 0.0f, std::sin(th)}, n, {0.5f, 0.5f}, glm::vec4(0.0f)});
        v.push_back({{0.0f, 1.0f, 0.0f}, n, {0.5f, 0.5f}, glm::vec4(0.0f)});
    }
    for (int s = 0; s < seg; ++s) {
        const std::uint32_t a = std::uint32_t(2 * s);
        idx.insert(idx.end(), {a, a + 1, a + 2});
    }
    return mesh = std::make_shared<Mesh>(v, idx);
}

MaterialRef Dye(Rgb color) { // one material a colour, shared
    static std::map<int, MaterialRef> made;
    const int key = (int(color.r) << 16) | (int(color.g) << 8) | int(color.b);
    if (auto it = made.find(key); it != made.end()) return it->second;
    MaterialRef m = Material::CreateLit("dye");
    const glm::vec3 c = glm::pow(Unit(color), glm::vec3(2.2f)); // (the shader works in linear light)
    m->Set("u_BaseColor", glm::vec4(c, 1.0f));
    m->Set("u_Roughness", 0.85f);
    m->Set("u_RimColor", glm::vec3(1.0f, 0.78f, 0.5f) * 0.3f);
    m->state.doubleSided = true;
    return made[key] = m;
}

void Piece(World& world, Entity head, const std::shared_ptr<Mesh>& mesh, const MaterialRef& material, glm::vec3 pos, glm::vec3 scale, glm::vec3 eulerDegrees = glm::vec3(0.0f)) {
    Entity e = world.CreateEntity("Look", head);
    e.Local().position = pos;
    e.Local().scale = scale;
    e.Local().rotation = glm::quat(glm::radians(eulerDegrees));
    e.Add<MeshRendererComponent>(mesh, material);
}

void SetTexture(Entity e, Handle<Texture> texture) { // its own copy of the material, wearing the repainted texture
    if (auto* mr = e.TryGet<MeshRendererComponent>())
        if (mr->material) {
            mr->material = std::make_shared<Material>(*mr->material);
            mr->material->SetTexture("u_AlbedoMap", texture);
        }
}

void SetTextureAll(Entity e, Handle<Texture> texture) {
    SetTexture(e, texture);
    for (Entity c : e.Children()) SetTextureAll(c, texture);
}

// Everything the Look asks for beyond the kit: colours, then the pieces. The head bone's own space has its
// origin at the neck: the crown is near y = 1, the face looks along +z (about 0.45 out), ears at x = +-0.54.
void ApplyLook(World& world, Entity model, CharacterClass cls, const look::Parts& p) {
    const bool barbarian = cls == CharacterClass::Barbarian;
    const int headHair = barbarian ? p.beardColor : p.hairColor;
    const bool shaved = p.hair == 5 && !barbarian;
    if (Entity head = model.FindChild(kHead[int(cls)]); head && (headHair || p.eyes || p.skin || shaved)) SetTexture(head, Repainted(cls, p, true));
    if (p.skin) { // bare legs and arms follow the face
        static const char* limbs[] = {"ArmLeft", "ArmRight", "Body", "LegLeft", "LegRight"};
        static const char* kit[] = {"Knight_", "Barbarian_", "Mage_", "Rogue_", "Rogue_"};
        for (const char* limb : limbs)
            if (Entity e = model.FindChild(std::string(kit[int(cls)]) + limb)) SetTexture(e, Repainted(cls, p, false));
    }
    Entity bone = model.FindChild("head");
    if (!bone) return;
    const auto ball = BallMesh();
    const auto cone = ConeMesh();
    // --- hair ---
    if (!HairHidden(cls) && p.hair >= 1 && p.hair <= 4) {
        const MaterialRef hair = Dye(HairRgb(cls, p.hairColor));
        const bool hatOn = p.hat && kHat[int(cls)];
        switch (p.hair) {
            case 1: // ponytail: a knot high at the back, the tail hanging from it
                Piece(world, bone, ball, hair, {0.0f, 0.74f, -0.50f}, {0.15f, 0.15f, 0.15f});
                Piece(world, bone, ball, hair, {0.0f, 0.40f, -0.66f}, {0.12f, 0.36f, 0.13f}, {-14.0f, 0.0f, 0.0f});
                break;
            case 2: // long: a curtain down the back to the shoulders, a lock either side
                Piece(world, bone, ball, hair, {0.0f, 0.34f, -0.30f}, {0.56f, 0.58f, 0.30f});
                Piece(world, bone, ball, hair, {-0.52f, 0.22f, 0.04f}, {0.10f, 0.40f, 0.17f}, {0.0f, 0.0f, -4.0f});
                Piece(world, bone, ball, hair, {0.52f, 0.22f, 0.04f}, {0.10f, 0.40f, 0.17f}, {0.0f, 0.0f, 4.0f});
                break;
            case 3: // a bun on top (not under a hat)
                if (!hatOn) Piece(world, bone, ball, hair, {0.0f, 1.08f, -0.16f}, {0.23f, 0.21f, 0.23f});
                else Piece(world, bone, ball, hair, {0.0f, 0.62f, -0.56f}, {0.20f, 0.19f, 0.17f}); // (worn low instead)
                break;
            case 4: // a mohawk: a crest of spikes from brow to nape
                if (!hatOn)
                    for (int i = 0; i < 6; ++i) {
                        const float t = float(i) / 5.0f, a = glm::mix(-0.55f, 1.25f, t); // around the skull, front to back
                        const glm::vec3 at(0.0f, 0.50f + std::cos(a) * 0.54f, -std::sin(a) * 0.52f);
                        Piece(world, bone, cone, hair, at, {0.10f, 0.46f - 0.12f * std::abs(t - 0.4f), 0.16f}, {glm::degrees(-a), 0.0f, 0.0f});
                    }
                break;
            default: break;
        }
    }
    // --- facial hair ---
    if (p.beard >= 1 && p.beard <= 4) {
        const MaterialRef beard = Dye(HairRgb(cls, p.beardColor ? p.beardColor : p.hairColor));
        const auto moustache = [&] {
            Piece(world, bone, ball, beard, {-0.10f, 0.17f, 0.49f}, {0.13f, 0.045f, 0.06f}, {0.0f, 0.0f, 14.0f});
            Piece(world, bone, ball, beard, {0.10f, 0.17f, 0.49f}, {0.13f, 0.045f, 0.06f}, {0.0f, 0.0f, -14.0f});
        };
        if (p.beard == 1) moustache();
        if (p.beard == 2) moustache(), Piece(world, bone, ball, beard, {0.0f, 0.0f, 0.43f}, {0.13f, 0.13f, 0.10f});
        if (p.beard == 3) { // a full beard: round the jaw and under the chin
            moustache();
            Piece(world, bone, ball, beard, {0.0f, 0.02f, 0.18f}, {0.50f, 0.20f, 0.34f});
            Piece(world, bone, ball, beard, {0.0f, -0.12f, 0.36f}, {0.20f, 0.16f, 0.14f});
        }
        if (p.beard == 4) { // sideburns
            Piece(world, bone, ball, beard, {-0.52f, 0.20f, 0.20f}, {0.06f, 0.22f, 0.13f});
            Piece(world, bone, ball, beard, {0.52f, 0.20f, 0.20f}, {0.06f, 0.22f, 0.13f});
        }
    }
    // --- a feminine build: long lashes (the slimmer frame is set on the whole model) ---
    if (p.body == 1) {
        const MaterialRef lash = Dye({18, 16, 20});
        Piece(world, bone, ball, lash, {-0.275f, 0.375f, 0.40f}, {0.075f, 0.022f, 0.035f}, {0.0f, 0.0f, 24.0f});
        Piece(world, bone, ball, lash, {0.275f, 0.375f, 0.40f}, {0.075f, 0.022f, 0.035f}, {0.0f, 0.0f, -24.0f});
    }
}
} // namespace

const char* BodyName(int body) { return body == 1 ? "Feminine" : "Masculine"; }
const char* HairName(int style) {
    static const char* names[] = {"As it comes", "Ponytail", "Long", "Bun", "Mohawk", "Shaved"};
    return names[std::clamp(style, 0, look::kHairStyles - 1)];
}
const char* BeardName(int style) {
    static const char* names[] = {"None", "Moustache", "Goatee", "Full beard", "Sideburns"};
    return names[std::clamp(style, 0, look::kBeards - 1)];
}
glm::vec3 HairSwatch(CharacterClass cls, int color) { return Unit(HairRgb(cls, color)); }
glm::vec3 EyeSwatch(int color) { return Unit(kEyeColor[std::clamp(color, 0, look::kEyeColors - 1)]); }
glm::vec3 SkinSwatch(CharacterClass cls, int tone, int body) {
    if (HasTemplate(cls, body) && tone <= 0) return Unit(TemplateAtlas(body, cls).skin);
    return Unit(SkinRgb(cls, tone));
}
bool HairHidden(CharacterClass cls) { return cls == CharacterClass::Archer; }
glm::vec3 ClaySkin(CharacterClass cls, int body) { return Unit(TemplateAtlas(body, cls).skin); }
bool HasTemplate(CharacterClass cls, int body) {
    static int known[2][int(CharacterClass::Count)] = {}; // 0 unknown, 1 yes, 2 no
    int& k = known[body & 1][int(cls)];
    if (!k) k = fs::Exists(kHeroModel[body & 1][int(cls)]) ? 1 : 2;
    return k == 1;
}
bool UsesTemplate(CharacterClass cls, Look looks) { return HasTemplate(cls, look::Split(looks).body); }

namespace {
Handle<Texture> MaskTexture(const MaskArt& art) {
    const std::string key = "mask:" + art.Hex();
    static std::map<std::string, Handle<Texture>> made;
    if (auto it = made.find(key); it != made.end()) return it->second;
    std::vector<std::uint8_t> px(std::size_t(MaskArt::kSize * MaskArt::kSize) * 4);
    for (std::size_t i = 0; i < art.cell.size(); ++i) {
        const std::uint32_t c = art.palette[art.cell[i] & 15];
        px[i * 4] = std::uint8_t(c >> 16), px[i * 4 + 1] = std::uint8_t(c >> 8), px[i * 4 + 2] = std::uint8_t(c), px[i * 4 + 3] = 255;
    }
    TextureDesc desc;
    desc.flipVertically = false;
    desc.generateMips = false;
    desc.filter = TextureFilter::Nearest; // crisp squares
    desc.anisotropy = 1.0f;
    desc.wrap = TextureWrap::ClampToEdge;
    const Handle<Texture> texture = Assets::AddTexture(key, Texture::FromRGBA(MaskArt::kSize, MaskArt::kSize, px.data(), desc, key));
    made[key] = texture;
    return texture;
}
} // namespace

void ApplyMask(Entity model, const MaskArt& art, bool wear) {
    Entity mask = model.FindChild("Mask");
    if (!mask) return;
    auto* mr = mask.TryGet<MeshRendererComponent>();
    if (!mr) return;
    if (!wear) {
        mr->visible = false;
        if (!mask.Has<HiddenPart>()) mask.Add<HiddenPart>();
        return;
    }
    if (mask.Has<HiddenPart>()) mask.Remove<HiddenPart>();
    mr->visible = true;
    SetTexture(mask, MaskTexture(art));
}

namespace {
// Shows the "<prefix><item id>" piece for the item worn and hides the rest. `anyFits`: an item with no piece
// of its own wears the first one there is (one pair of boots for every pair, until each has its own).
void ApplySlotGear(Entity model, const char* prefix, std::uint8_t item, bool anyFits = false) {
    std::string want = std::format("{}{}", prefix, int(item));
    if (item && anyFits) {
        bool have = false;
        std::string first;
        std::function<void(Entity)> look = [&](Entity e) {
            if (e.Name().starts_with(prefix)) {
                have |= e.Name() == want;
                if (first.empty()) first = e.Name();
            }
            for (Entity c : e.Children()) look(c);
        };
        look(model);
        if (!have && !first.empty()) want = first;
    }
    std::function<void(Entity)> walk = [&](Entity e) {
        const std::string& name = e.Name();
        if (name.starts_with(prefix))
            if (auto* mr = e.TryGet<MeshRendererComponent>()) {
                const bool show = item && name == want;
                mr->visible = show;
                if (show && e.Has<HiddenPart>()) e.Remove<HiddenPart>();
                if (!show && !e.Has<HiddenPart>()) e.Add<HiddenPart>();
            }
        for (Entity c : e.Children()) walk(c);
    };
    walk(model);
}

void ShowPart(Entity model, const std::string& part, bool show) {
    Entity e = model.FindChild(part);
    if (!e) return;
    auto* mr = e.TryGet<MeshRendererComponent>();
    if (!mr) return;
    mr->visible = show;
    if (show && e.Has<HiddenPart>()) e.Remove<HiddenPart>();
    if (!show && !e.Has<HiddenPart>()) e.Add<HiddenPart>();
}

// Each class's weapon pieces (what the Main Hand shows, the off-hand knife and spellbook included: they're part of
// the kit) and shields (what the Off Hand shows).
const std::vector<std::string> kWeaponParts[] = {
    {"1H_Sword", "2H_Sword", "1H_Sword_Offhand"},
    {"1H_Axe", "2H_Axe", "1H_Axe_Offhand", "Mug"},
    {"1H_Wand", "2H_Staff", "Spellbook", "Spellbook_open"},
    {"Knife", "Knife_Offhand", "1H_Crossbow", "2H_Crossbow", "Throwable"},
    {"Knife", "Knife_Offhand", "1H_Crossbow", "2H_Crossbow", "Throwable"},
};
const std::vector<std::string> kShieldParts[] = {
    {"Round_Shield", "Badge_Shield", "Rectangle_Shield", "Spike_Shield"}, {"Barbarian_Round_Shield"}, {}, {}, {}};
} // namespace

void ApplyGear(Entity model, CharacterClass cls, Look looks, Worn worn) {
    if (!model) return;
    const int c = std::clamp(int(cls), 0, int(CharacterClass::Count) - 1);
    const look::Parts parts = look::Split(looks);
    const std::vector<std::string>& styleHidden = kStyles[c][std::size_t(parts.style % StyleCount(cls))].hidden;
    auto inStyle = [&](const std::string& part) { return std::find(styleHidden.begin(), styleHidden.end(), part) == styleHidden.end(); };
    const bool shield = worn.off != 0 && !TwoHanded(worn.main) && !kShieldParts[c].empty(); // (a bow takes both hands)
    // A weapon with a look of its own ("Gear_Main_<id>": the swords, by metal) is held instead of the class's.
    const bool own = worn.main && model.FindChild(std::format("Gear_Main_{}", int(worn.main)));
    ApplySlotGear(model, "Gear_Main_", own ? worn.main : 0);
    // The class's weapon as its style carries it - while something else is in the Main Hand.
    for (const std::string& part : kWeaponParts[c]) ShowPart(model, part, worn.main && !own && inStyle(part));
    // The style's shield (or the class's own) - while something is in the Off Hand.
    bool styleShield = false;
    for (const std::string& part : kShieldParts[c]) styleShield |= inStyle(part);
    for (std::size_t k = 0; k < kShieldParts[c].size(); ++k) {
        const std::string& part = kShieldParts[c][k];
        ShowPart(model, part, shield && (styleShield ? inStyle(part) : k == 0));
    }
    // A barbarian with a shield swings the one-handed axe.
    if (cls == CharacterClass::Barbarian && shield && worn.main && !own) {
        ShowPart(model, "2H_Axe", false);
        ShowPart(model, "1H_Axe", true);
    }
    ApplySlotGear(model, "Gear_Head_", worn.head);
    ApplySlotGear(model, "Gear_Feet_", worn.feet, true);
}

void SetMoveSpeed(Entity model, float metresPerSecond) {
    if (!model.Valid()) return;
    auto* anim = model.TryGet<AnimatorComponent>();
    if (!anim) return;
    const HeroScale* hs = model.TryGet<HeroScale>();
    anim->blendParameter = metresPerSecond / (hs ? hs->scale : 1.0f);
}

Entity SpawnHero(World& world, CharacterClass cls, Entity parent, Look looks, const MaskArt* maskArt, Worn worn) {
    look::Parts parts = look::Split(looks);
    const bool clay = HasTemplate(cls, parts.body);
    Entity m = clay ? Spawn(world, kHeroModel[parts.body & 1][int(cls)], 0.0f, parent) : Spawn(world, kClassModel[int(cls)], 1.8f, parent);
    if (!m) return m;
    std::vector<std::string> hidden = kStyles[int(cls)][std::size_t(parts.style % StyleCount(cls))].hidden;
    if (!clay && !parts.hat && kHat[int(cls)]) hidden.emplace_back(kHat[int(cls)]);
    if (!clay && !parts.cape) hidden.emplace_back(kCape[int(cls)]);
    for (const std::string& part : hidden)
        if (Entity e = m.FindChild(part))
            if (auto* mr = e.TryGet<MeshRendererComponent>()) {
                mr->visible = false;
                e.Add<HiddenPart>();
            }
    SetRim(m, glm::vec3(1.0f, 0.78f, 0.5f) * 0.55f);
    if (clay) {
        // A blank face: the look is the skin colour, and the gear.
        if (parts.skin) {
            const Rgb to = parts.skin == look::kSkinCustom
                               ? Rgb{float((parts.skinRgb >> 16) & 0xFF), float((parts.skinRgb >> 8) & 0xFF), float(parts.skinRgb & 0xFF)}
                               : kSkinTone[std::clamp(parts.skin, 1, int(std::size(kSkinTone)) - 1)];
            if (Entity body = m.FindChild("Hero_Body")) SetTextureAll(body, TemplateSkin(parts.body, cls, to));
        }
        static const MaskArt plain = MaskArt::Default();
        ApplyMask(m, maskArt ? *maskArt : plain, parts.mask);
    } else {
        parts.hair = parts.beard = parts.eyes = parts.hairColor = parts.beardColor = 0; // (faces are as they come now)
        ApplyLook(world, m, cls, parts);
        if (parts.body == 1) m.Local().scale *= glm::vec3(0.9f, 0.97f, 0.9f); // slimmer, a touch shorter
    }
    ApplyGear(m, cls, looks, worn);
    if (const float s = look::HeightScale(looks); s != 1.0f) {
        m.Local().scale *= s; // everything on the hero is under the model, so it all grows (or shrinks) with them
        m.Add<HeroScale>(HeroScale{s});
    }
    if (auto* anim = m.TryGet<AnimatorComponent>()) {
        anim->clip = "Idle";
        anim->blendSpace = {{"Idle", 0.0f}, {"Walking_A", kWalkSpeed}, {"Running_A", kRunSpeed}};
        anim->UseBlendSpace(0.0f);
    }
    return m;
}

namespace {
void Gild(Entity e, bool boss) { // its own copies of the materials, so only this one glows
    if (auto* mr = e.TryGet<MeshRendererComponent>())
        if (mr->material) {
            mr->material = std::make_shared<Material>(*mr->material);
            mr->material->Set("u_RimColor", (boss ? glm::vec3(1.0f, 0.12f, 0.2f) : glm::vec3(1.0f, 0.62f, 0.12f)) * 1.5f);
            mr->material->Set("u_Emissive", boss ? glm::vec3(0.2f, 0.0f, 0.04f) : glm::vec3(0.16f, 0.07f, 0.0f));
        }
    for (Entity c : e.Children()) Gild(c, boss);
}
void Wrap(Entity e) { // the mummy's linen: its own copies of the materials, bone tinted to old cloth
    if (auto* mr = e.TryGet<MeshRendererComponent>())
        if (mr->material) {
            mr->material = std::make_shared<Material>(*mr->material);
            mr->material->Set("u_BaseColor", glm::vec4(1.45f, 1.18f, 0.8f, 1.0f)); // (over grey bone: old yellowed linen)
            mr->material->Set("u_Roughness", 0.95f);
        }
    for (Entity c : e.Children()) Wrap(c);
}
} // namespace

Entity SpawnSkeleton(World& world, MonsterKind kind, Entity parent, int rank) {
    const bool elite = rank != 0;
    kind = MonsterKind(std::min(int(kind), int(MonsterKind::Count) - 1));
    // (the beasts: a wolf about a metre at the ears, a spider most of a metre)
    // (the scorpion: its sting held a metre up)
    const float tall = kind == MonsterKind::Wolf ? 1.05f : kind == MonsterKind::Spider ? 0.75f : kind == MonsterKind::Scorpion ? 1.15f : kind == MonsterKind::Minion ? 1.45f : 1.75f;
    Entity m = Spawn(world, kMonsterModel[int(kind)], tall, parent);
    if (!m) return m;
    for (int hand = 0; hand < 2; ++hand) {
        const char* weapon = kMonsterWeapons[int(kind)][hand];
        if (!weapon) continue;
        Entity slot = m.FindChild(hand == 0 ? "handslot.r" : "handslot.l");
        auto wm = Assets::LoadModel(weapon);
        if (slot && wm) world.Instantiate(*wm, "Weapon", slot);
    }
    SetRim(m, IsBeast(kind) ? glm::vec3(0.3f, 0.25f, 0.2f) * 0.4f : kind == MonsterKind::Mummy ? glm::vec3(0.9f, 0.7f, 0.35f) * 0.35f
                                         : glm::vec3(0.45f, 0.85f, 0.75f) * 0.5f); // the skeletons: a cold, ghostly edge
    if (kind == MonsterKind::Mummy) Wrap(m);
    if (elite) m.Local().scale *= rank == 3 ? 2.6f : rank == 2 ? 1.75f : 1.3f; // (3: a world boss, a giant)
    if (auto* anim = m.TryGet<AnimatorComponent>()) {
        anim->blendSpace = {{"Idle", 0.0f}, {"Walking_D_Skeletons", kMonsterWalk}, {"Running_A", kMonsterChase}};
        anim->UseBlendSpace(0.0f);
    }
    if (elite) Gild(m, rank >= 2); // (after the weapons are in hand: they glow too)
    return m;
}

void PlayOnce(Entity model, const char* clip, float fade) {
    if (!model.Valid()) return;
    if (auto* anim = model.TryGet<AnimatorComponent>()) {
        anim->loop = false;
        anim->Play(clip, fade);
    }
}

void BackToLocomotion(Entity model, float fade) {
    if (!model.Valid()) return;
    if (auto* anim = model.TryGet<AnimatorComponent>()) {
        anim->loop = true;
        anim->UseBlendSpace(fade);
    }
}

} // namespace realms::client
