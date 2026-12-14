#include "Shared.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <queue>

namespace realms {

const char* ClassName(CharacterClass c) {
    switch (c) {
        case CharacterClass::Knight: return "Knight";
        case CharacterClass::Barbarian: return "Barbarian";
        case CharacterClass::Mage: return "Mage";
        case CharacterClass::Rogue: return "Rogue";
        case CharacterClass::Archer: return "Archer";
        default: return "?";
    }
}

const char* MonsterName(MonsterKind k) {
    switch (k) {
        case MonsterKind::Warrior: return "Skeleton Warrior";
        case MonsterKind::Minion: return "Skeleton Minion";
        case MonsterKind::Rogue: return "Skeleton Rogue";
        case MonsterKind::Mage: return "Skeleton Mage";
        case MonsterKind::Wolf: return "Grey Wolf";
        case MonsterKind::Spider: return "Giant Spider";
        case MonsterKind::Scorpion: return "Dune Scorpion";
        case MonsterKind::Mummy: return "Mummy";
        default: return "?";
    }
}

const char* RegionName(Region r, Realm realm) {
    if (realm == Realm::Darkwood) switch (r) {
            case Region::Meadows: return "The Murk";
            case Region::Town: return "Ashgrove";
            case Region::Forest: return "The Darkwood";
            case Region::Ruins: return "The Witch's Hollow";
            case Region::Lake: return "Gloomwater Bog";
            case Region::Mountains: return "The Barrow Hills";
            case Region::Frostwall: return "The Blackthorn";
            case Region::Farms: return "The Hanged Oak";
            default: break;
        }
    if (realm == Realm::Sunscar) switch (r) {
            case Region::Meadows: return "The Scorched Flats";
            case Region::Town: return "Palmwell";
            case Region::Forest: return "The Dune Sea";
            case Region::Ruins: return "The Valley of Kings";
            case Region::Lake: return "Mirage Pool";
            case Region::Mountains: return "The Red Cliffs";
            case Region::Frostwall: return "The Burning Rim";
            case Region::Farms: return "The Bone Fields";
            default: break;
        }
    if (realm == Realm::Rootdeep && r == Region::Depths) return "The Rootdeep";
    if (realm == Realm::Tomb && r == Region::Depths) return "The Buried Tomb";
    switch (r) {
        case Region::Depths: return "The Sunken Crypt";
        case Region::Meadows: return "Sunmeadow";
        case Region::Town: return "Hearthmoor";
        case Region::River: return "Willowrun";
        case Region::Forest: return "Thornwood";
        case Region::Ruins: return "The Old Keep";
        case Region::Farms: return "Goldfield Farms";
        case Region::Lake: return "Mirrormere";
        case Region::Mountains: return "Greyspire Hills";
        case Region::Frostwall: return "The Frostwall";
        default: return "";
    }
}

const char* RealmName(Realm r) {
    switch (r) {
        case Realm::Crypt: return "The Sunken Crypt";
        case Realm::Darkwood: return "The Darkwood";
        case Realm::Rootdeep: return "The Rootdeep";
        case Realm::Sunscar: return "The Sunscar";
        case Realm::Tomb: return "The Buried Tomb";
        default: return "Emberfall Valley";
    }
}
const char* BossName(Realm dungeon) { return dungeon == Realm::Rootdeep ? "The Hollow Witch" : dungeon == Realm::Tomb ? "The Sun King" : "The Bone King"; }
const char* WorldBossName(Realm zone) { return zone == Realm::Darkwood ? "Old Greymaw" : zone == Realm::Sunscar ? "The Sand Emperor" : "The Bone Colossus"; }
MonsterKind WorldBossKind(Realm zone) { return zone == Realm::Darkwood ? MonsterKind::Wolf : zone == Realm::Sunscar ? MonsterKind::Scorpion : MonsterKind::Warrior; }
const char* ZoneKey(Realm zone) { return zone == Realm::Darkwood ? "darkwood" : zone == Realm::Sunscar ? "sunscar" : "valley"; }
std::optional<Realm> ZoneFromKey(std::string_view key) {
    if (key == "valley") return Realm::Valley;
    if (key == "darkwood") return Realm::Darkwood;
    if (key == "sunscar" || key == "desert") return Realm::Sunscar;
    return std::nullopt;
}
const char* MatName(Mat m) {
    static const char* names[] = {"Wood", "Stone", "Iron", "Herbs", "Bone", "Ember Core"};
    return names[int(m) % int(Mat::Count)];
}
const char* NodeName(NodeKind k) {
    static const char* names[] = {"Tree", "Rock", "Iron vein", "Herbs"};
    return names[int(k) % int(NodeKind::Count)];
}
const char* NodeVerb(NodeKind k) {
    static const char* verbs[] = {"Chop", "Quarry", "Mine", "Pick"};
    return verbs[int(k) % int(NodeKind::Count)];
}
Mat NodeGives(NodeKind k) {
    static const Mat gives[] = {Mat::Wood, Mat::Stone, Mat::Iron, Mat::Herb};
    return gives[int(k) % int(NodeKind::Count)];
}
float NodeRespawnSeconds(NodeKind k) {
    static const float seconds[] = {60.0f, 75.0f, 120.0f, 45.0f};
    return seconds[int(k) % int(NodeKind::Count)];
}

std::string CleanName(std::string_view raw) {
    std::string out;
    for (char c : raw)
        if (c >= 32 && c < 127 && out.size() < std::size_t(kNameMax)) out.push_back(c);
    while (!out.empty() && out.front() == ' ') out.erase(out.begin());
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out.empty() ? std::string("Wanderer") : out;
}

std::string CleanAccount(std::string_view raw) {
    std::string out;
    for (char c : raw) {
        if (c == ' ') continue;
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok) return {};
        out.push_back(c);
    }
    return out.size() >= 3 && out.size() <= std::size_t(kNameMax) ? out : std::string();
}

std::string CleanChat(std::string_view raw) {
    std::string out;
    for (char c : raw)
        if (c >= 32 && c < 127 && out.size() < std::size_t(kChatMax)) out.push_back(c);
    return out;
}

// ------------------------------------------------------------------------------------------
// Movement
// ------------------------------------------------------------------------------------------
void StepMove(MoveState& s, const MoveInput& in, const Zone& zone) {
    if (s.locked) { // in a battle: stand still (the battle moves you, from milestone 4)
        s.speed = 0.0f;
        return;
    }
    glm::vec2 dir(float(in.dx) / 127.0f, float(in.dz) / 127.0f);
    const float len = glm::length(dir);
    if (len > 1.0f) dir /= len;
    const glm::vec2 before = s.pos;
    if (len > 0.05f) {
        const float speed = (in.flags & kRun) ? kRunSpeed : kWalkSpeed;
        s.pos = zone.Resolve(s.pos + dir * speed * kTickDt, kPlayerRadius);
        s.yaw = std::atan2(-dir.x, -dir.y); // rotation about Y that turns Ember's forward (-Z) to dir
    }
    s.speed = glm::length(s.pos - before) / kTickDt;
}

// ------------------------------------------------------------------------------------------
// Zone: assets
// ------------------------------------------------------------------------------------------
const std::vector<std::string>& Zone::Assets() {
    static const std::vector<std::string> assets = [] {
        std::vector<std::string> a;
        for (const char* n : {"hex_grass", "hex_water", "mountain_A_grass_trees", "mountain_B_grass", "mountain_C_grass_trees",
                              "mountain_A_grass", "hills_A_trees", "hills_B_trees", "hills_C_trees", "hills_C", "trees_A_large",
                              "trees_B_large", "trees_A_medium", "trees_B_medium", "trees_A_small", "trees_B_small",
                              "tree_single_A", "tree_single_B", "rock_single_A", "rock_single_C", "rock_single_E",
                              "building_tavern_yellow", "building_market_yellow", "building_blacksmith_yellow",
                              "building_home_A_yellow", "building_home_B_yellow", "building_well_yellow",
                              "building_windmill_yellow", "building_church_yellow", "building_barracks_yellow",
                              "building_grain", "building_bridge_A", "building_destroyed", "building_dirt",
                              "fence_wood_straight", "barrel", "crate_A_big", "crate_B_small", "sack", "tent", "wheelbarrow",
                              "flag_yellow", "resource_lumber", "resource_stone", "waterlily_A", "waterlily_B", "waterplant_A",
                              "waterplant_B", "building_tavern_green", "building_blacksmith_green", "building_market_green", "building_home_A_green",
                              "building_home_B_green", "building_lumbermill_green", "tree_single_A_cut", "tree_single_B_cut"})
            a.push_back(std::string("assets/hex/") + n + ".gltf");
        for (char t = 'A'; t <= 'M'; ++t) a.push_back(std::string("assets/hex/hex_road_") + t + ".gltf");
        for (char t = 'A'; t <= 'L'; ++t) a.push_back(std::string("assets/hex/hex_river_") + t + ".gltf");
        a.push_back("assets/hex/hex_river_crossing_A.gltf");
        a.push_back("assets/hex/hex_river_crossing_B.gltf");
        for (const char* n : {"wall_broken", "wall_half", "wall_arched", "pillar", "rubble_large", "rubble_half", "column",
                              "torch_lit", "banner_patternA_red", "chest", "barrel_large", "crates_stacked",
                              "pillar_decorated", "banner_patternA_yellow", "coin_stack_large", "coin_stack_medium", "trunk_large_B"})
            a.push_back(std::string("assets/dungeon/") + n + ".gltf.glb");
        // the Sunscar's: Palmwell's red houses, and the desert's own tiles (KayKit's, on a sand palette) and palms
        for (const char* n : {"building_tavern_red", "building_blacksmith_red", "building_market_red", "building_home_A_red",
                              "building_home_B_red", "building_well_red", "building_tower_A_red", "building_church_red"})
            a.push_back(std::string("assets/hex/") + n + ".gltf");
        for (const char* n : {"sand_hex", "dune_A", "dune_B", "dune_C", "cliff_A", "cliff_B", "cliff_C", "sandrock_A", "sandrock_C", "sandrock_E"})
            a.push_back(std::string("assets/desert/") + n + ".gltf");
        for (char t = 'A'; t <= 'M'; ++t) a.push_back(std::string("assets/desert/sand_road_") + t + ".gltf");
        for (const char* n : {"palm_A", "palm_B", "pyramid"}) a.push_back(std::string("assets/desert/") + n + ".glb");
        return a;
    }();
    return assets;
}

int Zone::AssetIndex(std::string_view file) {
    const auto& a = Assets();
    for (std::size_t i = 0; i < a.size(); ++i) {
        const std::string& p = a[i];
        const auto slash = p.find_last_of('/');
        const std::string_view name = std::string_view(p).substr(slash + 1);
        if (name == file || name.substr(0, name.find('.')) == file) return int(i);
    }
    return -1;
}

void Zone::Add(std::string_view asset, glm::vec2 pos, float yaw, float scale, float collide, float y) {
    const int i = AssetIndex(asset);
    if (i < 0) return;
    m_props.push_back({std::uint16_t(i), pos, yaw, scale, y});
    if (collide > 0.0f) Block(pos, collide);
}

// ------------------------------------------------------------------------------------------
// Zone: hex grid
// ------------------------------------------------------------------------------------------
glm::vec2 Zone::HexCenter(int col, int row) const {
    const float x = float(col) * kHexWidth + ((row & 1) ? kHexWidth * 0.5f : 0.0f);
    const float z = float(row) * kHexRow;
    return {x - float(kCols - 1) * kHexWidth * 0.5f - kHexWidth * 0.25f, z - float(kRows - 1) * kHexRow * 0.5f};
}

HexCoord Zone::HexAt(glm::vec2 pos) const {
    // Nearest centre among the rows around the point (exact for hexagons).
    const float z0 = -float(kRows - 1) * kHexRow * 0.5f;
    const int r0 = int(std::floor((pos.y - z0) / kHexRow));
    HexCoord best{-1, -1};
    float bestD = std::numeric_limits<float>::max();
    for (int r = r0 - 1; r <= r0 + 2; ++r) {
        const float x0 = HexCenter(0, r).x;
        const int c0 = int(std::floor((pos.x - x0) / kHexWidth));
        for (int c = c0 - 1; c <= c0 + 2; ++c) {
            const float d = glm::distance(HexCenter(c, r), pos);
            if (d < bestD) bestD = d, best = {c, r};
        }
    }
    return best;
}

HexCoord Zone::Neighbor(HexCoord h, int dir) {
    const bool odd = (h.r & 1) != 0;
    switch (((dir % 6) + 6) % 6) {
        case 0: return {h.c + 1, h.r};
        case 1: return {odd ? h.c + 1 : h.c, h.r + 1};
        case 2: return {odd ? h.c : h.c - 1, h.r + 1};
        case 3: return {h.c - 1, h.r};
        case 4: return {odd ? h.c : h.c - 1, h.r - 1};
        default: return {odd ? h.c + 1 : h.c, h.r - 1};
    }
}

std::vector<HexCoord> Zone::FindPath(HexCoord from, HexCoord to) const {
    if (!Walkable(from) || !Walkable(to)) return {};
    std::vector<int> prev(std::size_t(kCols * kRows), -2);
    std::vector<int> queue{int(Index(from))};
    prev[Index(from)] = -1;
    for (std::size_t q = 0; q < queue.size(); ++q) {
        const HexCoord h{queue[q] % kCols, queue[q] / kCols};
        if (h == to) break;
        for (int dir = 0; dir < 6; ++dir) {
            const HexCoord nb = Neighbor(h, dir);
            if (!Walkable(nb) || prev[Index(nb)] != -2) continue;
            prev[Index(nb)] = queue[q];
            queue.push_back(int(Index(nb)));
        }
    }
    if (prev[Index(to)] == -2) return {};
    std::vector<HexCoord> path;
    for (int i = int(Index(to)); i >= 0; i = prev[std::size_t(i)]) path.push_back({i % kCols, i / kCols});
    std::reverse(path.begin(), path.end());
    return path;
}

// ------------------------------------------------------------------------------------------
// Zone: choosing road / river tiles. Each KayKit tile connects certain edges (bit e = edge e);
// rotating a tile by k * 60 degrees turns edge e into edge e - k.
// ------------------------------------------------------------------------------------------
namespace {
constexpr std::uint8_t kTileMasks[13] = {9, 40, 24, 42, 41, 11, 28, 29, 54, 15, 62, 63, 8}; // A..M
std::uint8_t Rotate(std::uint8_t mask, int k) {
    std::uint8_t out = 0;
    for (int e = 0; e < 6; ++e)
        if (mask & (1 << e)) out |= std::uint8_t(1 << (((e - k) % 6 + 6) % 6));
    return out;
}
struct TileChoice {
    int tile = -1; // 0 = A ...
    int turns = 0;
};
TileChoice Match(std::uint8_t mask, int tileCount) {
    for (int t = 0; t < tileCount; ++t)
        for (int k = 0; k < 6; ++k)
            if (Rotate(kTileMasks[t], k) == mask) return {t, k};
    return {};
}
constexpr float kSixth = 1.0471976f; // 60 degrees

struct Rng { // xorshift32: the same sequence on every machine
    std::uint32_t s;
    std::uint32_t Next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
    float Float() { return float(Next() >> 8) / 16777216.0f; }
    int Int(int n) { return int(Next() % std::uint32_t(n)); }
};
} // namespace

void Zone::PlaceTile(HexCoord h, std::uint8_t roadMask, std::uint8_t riverMask) {
    const glm::vec2 p = HexCenter(h);
    if (riverMask && roadMask) {
        // A bridge: lay the river (a crossing tile when one fits), then a wooden bridge along the road.
        bool placed = false;
        for (int k = 0; k < 6 && !placed; ++k)
            for (int variant = 0; variant < 2 && !placed; ++variant) {
                const std::uint8_t road = variant == 0 ? 18 : 36; // {1,4} or {2,5}
                if (Rotate(9, k) == riverMask && Rotate(road, k) == roadMask) {
                    Add(variant == 0 ? "hex_river_crossing_A" : "hex_river_crossing_B", p, float(k) * kSixth, kHexScale, 0.0f);
                    placed = true;
                }
            }
        if (!placed) {
            const TileChoice river = Match(riverMask, 12);
            Add(river.tile >= 0 ? std::string("hex_river_") + char('A' + river.tile) : std::string("hex_water"), p,
                float(river.turns) * kSixth, kHexScale, 0.0f);
        }
        int edge = 0;
        while (edge < 6 && !(roadMask & (1 << edge))) ++edge;
        // the bridge model runs towards its own edge 1 (60 degrees round from +X); a yaw of t turns it back by t
        Add("building_bridge_A", p, float(1 - edge) * kSixth, kHexScale, 0.0f);
        return;
    }
    if (riverMask) {
        const TileChoice t = Match(riverMask, 12);
        Add(t.tile >= 0 ? std::string("hex_river_") + char('A' + t.tile) : std::string("hex_water"), p, float(t.turns) * kSixth, kHexScale, 0.0f);
        return;
    }
    const TileChoice t = Match(roadMask, 13);
    const bool sand = m_realm == Realm::Sunscar;
    Add(t.tile >= 0 ? std::string(sand ? "sand_road_" : "hex_road_") + char('A' + t.tile) : std::string(sand ? "sand_hex" : "hex_grass"), p, float(t.turns) * kSixth, kHexScale, 0.0f);
}

// ------------------------------------------------------------------------------------------
// Zone: the world
// ------------------------------------------------------------------------------------------
Zone::Zone(std::uint32_t seed, Realm realm) : m_realm(realm) {
    Rng rng{seed * 2654435761u + 1u};
    const std::size_t n = std::size_t(kCols * kRows);
    m_ground.assign(n, Ground::Grass);
    m_region.assign(n, Region::Meadows);
    std::vector<std::uint8_t> roadMask(n, 0), riverMask(n, 0);
    auto hexDist = [&](HexCoord a, HexCoord b) { return glm::distance(HexCenter(a), HexCenter(b)) / kHexWidth; };
    auto ground = [&](HexCoord h) -> Ground& { return m_ground[Index(h)]; };

    // The valley's landmarks, where they stood on the first, smaller map (30 x 28 hexes), spread out by
    // kSpread from the middle: everything is the same direction from everything else, just farther.
    constexpr float kSpread = 1.7f;
    const auto was = [&](int c, int r) {
        const float x = float(c) * 8.0f + (r & 1 ? 4.0f : 0.0f) - 29.0f * 4.0f - 2.0f, z = float(r) * kHexRow - 27.0f * kHexRow * 0.5f;
        return HexAt(glm::vec2(x, z) * kSpread);
    };
    m_town = was(19, 13);
    HexCoord ruins = was(20, 4), farms = was(21, 22), lake = was(25, 10), clearing = was(5, 14);
    const bool root = realm == Realm::Rootdeep, tomb = realm == Realm::Tomb; // the Darkwood's and the Sunscar's dungeons (dug as the crypt is)
    const bool crypt = realm == Realm::Crypt || root || tomb, dark = realm == Realm::Darkwood, sand = realm == Realm::Sunscar;
    if (dark) { // the Darkwood: a camp by the road in from the valley (south), the witch's hollow far to the north,
                // a bog to the east, and the hanged oak (in the valley's farms' place) to the west
        m_town = HexAt({8.0f, 112.0f});
        ruins = HexAt({-14.0f, -120.0f});
        lake = HexAt({105.0f, -20.0f});
        farms = HexAt({-110.0f, 10.0f});
        clearing = HexAt({40.0f, 40.0f});
    }
    if (sand) { // the Sunscar: Palmwell round its well in the west (the road in from the Darkwood), the Valley of Kings far to
                // the east, the Bone Fields north, Mirage Pool in the middle, an old caravan camp south, the Dune Sea between
        m_town = HexAt({-112.0f, 18.0f});
        ruins = HexAt({118.0f, -16.0f});
        farms = HexAt({-6.0f, -122.0f});
        lake = HexAt({14.0f, 28.0f});
        clearing = HexAt({28.0f, 124.0f});
    }
    const HexCoord dunes = HexAt({72.0f, 72.0f}); // (the Sunscar) the middle of the Dune Sea
    std::vector<HexCoord> halls; // (the crypt) the middles of its halls
    if (crypt) {
        // Solid rock, with a winding way cut through it: the stairs, the halls of skeletons (three in the crypt,
        // five in the Rootdeep, which winds down and back), the boss's hall, and behind it the treasure and the crystal.
        m_ground.assign(n, Ground::Mountain);
        m_region.assign(n, Region::Depths);
        static const std::vector<HexCoord> cryptWay = {{4, 14}, {9, 9}, {14, 17}, {19, 10}, {23, 15}, {27, 15}};
        static const std::vector<HexCoord> rootWay = {{5, 30}, {10, 24}, {15, 32}, {21, 25}, {26, 33}, {31, 26}, {36, 31}, {40, 31}};
        static const std::vector<HexCoord> tombWay = {{4, 44}, {9, 37}, {14, 45}, {20, 38}, {25, 46}, {31, 39}, {36, 47}, {42, 40}, {47, 44}, {51, 44}};
        const std::vector<HexCoord>& way = root ? rootWay : tomb ? tombWay : cryptWay;
        const auto carve = [&](HexCoord h, int radius) {
            for (int r = h.r - radius; r <= h.r + radius; ++r)
                for (int c = h.c - radius - 1; c <= h.c + radius + 1; ++c) {
                    const HexCoord x{c, r};
                    if (c < 1 || r < 1 || c >= kCols - 1 || r >= kRows - 1) continue;
                    if (glm::distance(HexCenter(x), HexCenter(h)) <= (float(radius) + 0.2f) * kHexWidth) ground(x) = Ground::Cave;
                }
        };
        for (std::size_t i = 0; i + 1 < way.size(); ++i) {
            const glm::vec2 a = HexCenter(way[i]), b = HexCenter(way[i + 1]);
            const int steps = int(glm::distance(a, b) / 3.0f) + 1;
            for (int k = 0; k <= steps; ++k) carve(HexAt(glm::mix(a, b, float(k) / float(steps))), 1); // three hexes wide: room to fight
        }
        for (std::size_t i = 1; i + 1 < way.size(); ++i) carve(way[i], 2), halls.push_back(way[i]);
        const std::size_t last = way.size() - 1;
        m_town = way[0];
        m_gate = HexCenter(way[0]);
        for (std::size_t i = 1; i + 2 <= last; ++i) m_camps.push_back(HexCenter(way[i]));
        m_bossHall = HexCenter(way[last - 1]);
        m_chest = HexCenter(way[last]) + glm::vec2(1.5f, -2.5f);
        m_crystal = HexCenter(way[last]) + glm::vec2(3.0f, 2.0f);
    }
    if (!crypt) {
    // 1. The edge: a rough circle (a few slow waves on its radius), ice outside it, hills just inside.
    {
        const float a1 = rng.Float() * 6.283f, a2 = rng.Float() * 6.283f, a3 = rng.Float() * 6.283f;
        const auto rim = [&](float angle) {
            return kRimRadius * (1.0f + 0.07f * std::sin(3.0f * angle + a1) + 0.04f * std::sin(5.0f * angle + a2) + 0.025f * std::sin(8.0f * angle + a3));
        };
        for (int r = 0; r < kRows; ++r)
            for (int c = 0; c < kCols; ++c) {
                const HexCoord h{c, r};
                const glm::vec2 p = HexCenter(h);
                const float d = glm::length(p), edge = rim(std::atan2(p.y, p.x));
                if (d > edge || c == 0 || r == 0 || c == kCols - 1 || r == kRows - 1) {
                    ground(h) = Ground::Ice;
                    m_region[Index(h)] = Region::Frostwall;
                } else if (d > edge - 1.3f * kHexWidth) {
                    ground(h) = rng.Float() < 0.6f ? Ground::Hill : Ground::Grass;
                    m_region[Index(h)] = Region::Mountains;
                }
            }
        // Peaks: a few rocky outcrops out in the wilds, ringed with hills.
        for (int k = 0; k < 5; ++k) {
            for (int tries = 0; tries < 50; ++tries) {
                const float ang = rng.Float() * 6.283f, rad = kRimRadius * (0.45f + 0.35f * rng.Float());
                const HexCoord at = HexAt(glm::vec2(std::cos(ang), std::sin(ang)) * rad);
                if (!InGrid(at) || ground(at) != Ground::Grass) continue;
                if (hexDist(at, m_town) < 9.0f || hexDist(at, ruins) < 6.0f || hexDist(at, farms) < 7.0f || hexDist(at, lake) < 6.0f ||
                    hexDist(at, clearing) < 5.0f)
                    continue;
                for (int r = at.r - 3; r <= at.r + 3; ++r)
                    for (int c = at.c - 3; c <= at.c + 3; ++c) {
                        const HexCoord h{c, r};
                        if (!InGrid(h) || ground(h) != Ground::Grass) continue;
                        const float d = hexDist(h, at);
                        if (d < 1.1f) ground(h) = Ground::Mountain, m_region[Index(h)] = Region::Mountains;
                        else if (d < 2.3f && rng.Float() < 0.75f) ground(h) = Ground::Hill, m_region[Index(h)] = Region::Mountains;
                    }
                break;
            }
        }
    }

    // 2. The lake.
    for (int r = 0; r < kRows; ++r)
        for (int c = 0; c < kCols; ++c)
            if (hexDist({c, r}, lake) < 2.6f && ground({c, r}) == Ground::Grass) {
                ground({c, r}) = Ground::Lake;
                m_region[Index({c, r})] = Region::Lake;
            }

    // 3. The river: from the northern hills to the southern ones, meandering south. (None in the Darkwood or the Sunscar.)
    if (!dark && !sand) {
        std::vector<HexCoord> path;
        // from under the ice in the north, meandering south, back under the ice
        const HexCoord top = was(11, 1);
        const int lo = was(9, 10).c, hi = was(13, 10).c;
        HexCoord h{top.c, 0};
        while (h.r < kRows - 1 && ground(h) == Ground::Ice) h = Neighbor(h, h.r & 1 ? 2 : 1);
        path.push_back(h);
        int lastDir = 1, firstDir = -1;
        while (h.r < kRows - 2) {
            int dir = rng.Float() < 0.5f ? 1 : 2; // south-east or south-west
            if (rng.Float() < 0.55f) dir = lastDir; // runs a little straight
            if (h.c <= lo) dir = 1;
            if (h.c >= hi) dir = 2;
            const HexCoord next = Neighbor(h, dir);
            if (ground(next) == Ground::Ice) break;
            h = next;
            lastDir = dir;
            if (firstDir < 0) firstDir = dir;
            path.push_back(h);
        }
        for (std::size_t i = 0; i < path.size(); ++i) {
            const HexCoord p = path[i];
            std::uint8_t mask = 0;
            for (int d = 0; d < 6; ++d) {
                const HexCoord nb = Neighbor(p, d);
                if ((i > 0 && nb == path[i - 1]) || (i + 1 < path.size() && nb == path[i + 1])) mask |= std::uint8_t(1 << d);
            }
            if (i == 0) mask |= std::uint8_t(1 << ((firstDir + 3) % 6)); // flows out from under the ice...
            if (i + 1 == path.size()) mask |= std::uint8_t(1 << ((lastDir) % 6)); // ...and back under it
            riverMask[Index(p)] = mask;
            ground(p) = Ground::River;
            m_region[Index(p)] = Region::River;
        }
    }

    // 4. The forest west of the river, with a clearing; and copses here and there in the meadows.
    const float forestEdge = (float(was(9, 10).c) - float(kCols - 1) * 0.5f) * kHexWidth;
    for (int r = 1; r < kRows - 1; ++r)
        for (int c = 1; c < kCols - 1; ++c) {
            const HexCoord h{c, r};
            if (ground(h) != Ground::Grass || hexDist(h, clearing) < 1.2f) continue;
            if (sand) { // date palms round the oasis; the Dune Sea's dunes
                if (hexDist(h, lake) < 4.6f && hexDist(h, lake) > 2.5f && rng.Float() < 0.45f) ground(h) = Ground::Forest;
                else if (hexDist(h, dunes) < 9.0f && hexDist(h, m_town) > 6.0f && rng.Float() < 0.3f) ground(h) = Ground::Hill;
                continue;
            }
            if (dark) { // trees everywhere, but for glades round the camp, the hollow, the oak and the clearing
                if (hexDist(h, m_town) < 3.6f || hexDist(h, ruins) < 3.0f || hexDist(h, farms) < 2.2f || hexDist(h, clearing) < 2.0f) continue;
                if (rng.Float() < 0.82f) ground(h) = Ground::Forest;
                continue;
            }
            if (HexCenter(h).x > forestEdge) continue;
            if (rng.Float() < 0.72f) ground(h) = Ground::Forest;
        }
    for (int k = 0; k < (dark ? 0 : 18); ++k) {
        const HexCoord at{1 + rng.Int(kCols - 2), 1 + rng.Int(kRows - 2)};
        if (ground(at) != Ground::Grass || hexDist(at, m_town) < 7.0f || hexDist(at, farms) < 5.0f || hexDist(at, ruins) < 5.0f) continue;
        for (int r = at.r - 2; r <= at.r + 2; ++r)
            for (int c = at.c - 2; c <= at.c + 2; ++c)
                if (InGrid({c, r}) && ground({c, r}) == Ground::Grass && hexDist({c, r}, at) < 1.9f && rng.Float() < 0.7f)
                    ground({c, r}) = sand ? (rng.Float() < 0.5f ? Ground::Hill : Ground::Grass) : Ground::Forest; // (the Sunscar: a few dunes)
    }

    // 5. Roads from the town square to each area (cheapest path; one river crossing at most).
    auto cost = [&](HexCoord h) -> float {
        switch (ground(h)) {
            case Ground::Grass: return 1.0f;
            case Ground::Road: return 0.6f; // join existing roads
            case Ground::Forest: return 2.0f;
            case Ground::Hill: return 8.0f;
            case Ground::Ice: return -1.0f;
            case Ground::River: return 12.0f;
            default: return -1.0f; // lake, mountain: no
        }
    };
    auto route = [&](HexCoord from, HexCoord to) {
        std::vector<float> dist(n, std::numeric_limits<float>::max());
        std::vector<int> prev(n, -1);
        using Item = std::pair<float, int>;
        std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
        dist[Index(from)] = 0.0f;
        open.push({0.0f, int(Index(from))});
        while (!open.empty()) {
            auto [d, i] = open.top();
            open.pop();
            if (d > dist[std::size_t(i)]) continue;
            const HexCoord h{i % kCols, i / kCols};
            if (h == to) break;
            for (int dir = 0; dir < 6; ++dir) {
                const HexCoord nb = Neighbor(h, dir);
                if (!InGrid(nb)) continue;
                const float c = cost(nb);
                if (c < 0.0f) continue;
                const float nd = d + c + 0.01f * float(dir); // tiny tie-break keeps paths stable
                if (nd < dist[Index(nb)]) {
                    dist[Index(nb)] = nd;
                    prev[Index(nb)] = i;
                    open.push({nd, int(Index(nb))});
                }
            }
        }
        std::vector<HexCoord> path;
        for (int i = int(Index(to)); i >= 0; i = prev[std::size_t(i)]) path.push_back({i % kCols, i / kCols});
        std::reverse(path.begin(), path.end());
        if (path.empty() || !(path.front() == from)) return;
        for (std::size_t k = 0; k < path.size(); ++k) {
            const HexCoord p = path[k];
            for (int dir = 0; dir < 6; ++dir) {
                const HexCoord nb = Neighbor(p, dir);
                if ((k > 0 && nb == path[k - 1]) || (k + 1 < path.size() && nb == path[k + 1])) roadMask[Index(p)] |= std::uint8_t(1 << dir);
            }
            if (ground(p) == Ground::River) ground(p) = Ground::Bridge;
            else if (ground(p) != Ground::Bridge) ground(p) = Ground::Road;
        }
    };
    if (sand) {
        route(m_town, HexCoord{ruins.c, ruins.r + 2}); // to the pyramid's door (it faces south)
        route(m_town, farms);
        route(m_town, HexCoord{lake.c - 4, lake.r + 1});
        route(m_town, clearing);
    } else if (dark) {
        route(m_town, ruins);
        route(m_town, Neighbor(farms, 0));
        route(m_town, HexCoord{lake.c - 4, lake.r + 1});
        route(m_town, clearing);
    } else {
        route(m_town, HexCoord{ruins.c, ruins.r + 1}); // through a gap in the keep's wall
        route(m_town, HexCoord{farms.c, farms.r - 2});
        route(m_town, HexCoord{lake.c - 4, lake.r + 1}); // (to the shore)
        route(m_town, Neighbor(clearing, 0)); // to the edge of the clearing (the camp stays grass)
    }
    // The ways to the other zones: a road from town to the edge, ending at a gap in the wall (the valley: west, into
    // the Thornwood; the Darkwood: south, back to the valley, and east, out to the Sunscar; the Sunscar: west).
    const auto makeWay = [&](glm::vec2 from, glm::vec2 out, Realm to) {
        out = glm::normalize(out);
        HexCoord last = m_town;
        for (float d = 20.0f; d < kRimRadius * 1.3f; d += kHexWidth * 0.5f) {
            const HexCoord h = HexAt(from + out * d);
            if (!InGrid(h) || ground(h) == Ground::Ice) break;
            if (ground(h) != Ground::Lake && ground(h) != Ground::River) last = h;
        }
        m_ways.push_back({HexCenter(last), to});
        for (int dir = 0; dir < 6; ++dir) // the gap: the ice (the thicket, the rim's rock) beyond it opened
            if (const HexCoord nb = Neighbor(last, dir); InGrid(nb) && ground(nb) == Ground::Ice) ground(nb) = Ground::Grass, m_travelGap.push_back(nb);
        if (ground(last) == Ground::Hill || ground(last) == Ground::Mountain || ground(last) == Ground::Forest) ground(last) = Ground::Grass;
        route(m_town, last);
    };
    if (dark) {
        makeWay(HexCenter(m_town), {0.0f, 1.0f}, Realm::Valley);
        makeWay({0.0f, 30.0f}, {1.0f, 0.05f}, Realm::Sunscar);
    } else if (sand) {
        makeWay(HexCenter(m_town), {-1.0f, 0.0f}, Realm::Darkwood);
    } else {
        makeWay({0.0f, 6.0f}, {-1.0f, 0.05f}, Realm::Darkwood);
    }

    // 6. Regions around the landmarks.
    for (int r = 0; r < kRows; ++r)
        for (int c = 0; c < kCols; ++c) {
            const HexCoord h{c, r};
            Region& reg = m_region[Index(h)];
            if (reg == Region::Mountains || reg == Region::Lake || reg == Region::Frostwall) continue;
            if (hexDist(h, m_town) < 3.2f) reg = Region::Town;
            else if (hexDist(h, ruins) < 3.4f) reg = Region::Ruins;
            else if (hexDist(h, farms) < 4.0f) reg = Region::Farms;
            else if (ground(h) == Ground::River || ground(h) == Ground::Bridge) reg = Region::River;
            else if (sand) { // the oasis's palms (its name with its water), the Dune Sea
                if (hexDist(h, lake) < 5.0f) reg = Region::Lake;
                else if (hexDist(h, dunes) < 9.5f) reg = Region::Forest;
            }
            else if ((dark || HexCenter(h).x < forestEdge + kHexWidth) && ground(h) != Ground::Hill) reg = Region::Forest;
            if (dark && reg == Region::Farms) reg = Region::Farms; // (the hanged oak: grass, its own name)
            if (reg == Region::Town && ground(h) == Ground::Grass) ground(h) = Ground::Town;
            if (reg == Region::Ruins && ground(h) == Ground::Grass) ground(h) = Ground::Ruins;
            if (reg == Region::Farms && ground(h) == Ground::Grass && !dark && !sand) ground(h) = Ground::Farm;
        }

    } // (the valley)
    m_roadEdges = roadMask;
    m_riverEdges = riverMask;

    // 7. Tiles and everything standing on them.
    const float S = kHexScale;
    const glm::vec2 square = HexCenter(m_town);
    int innerBuilding = 0, townBuilding = 0;
    for (int r = 0; r < kRows; ++r)
        for (int c = 0; c < kCols; ++c) {
            const HexCoord h{c, r};
            const glm::vec2 p = HexCenter(h);
            const float turn = float(rng.Int(6)) * kSixth;
            auto jitter = [&](float amount) { return p + glm::vec2(rng.Float() * 2.0f - 1.0f, rng.Float() * 2.0f - 1.0f) * amount; };
            const std::uint8_t road = roadMask[Index(h)], river = riverMask[Index(h)];
            switch (ground(h)) {
                case Ground::River:
                case Ground::Bridge:
                    PlaceTile(h, road, river);
                    if (ground(h) == Ground::River) Block(p, 3.9f);
                    else { // a bridge: walls of water either side of the road
                        for (int e = 0; e < 6; ++e)
                            if ((river & (1 << e)) && !(road & (1 << e))) {
                                const float a = float(e) * kSixth;
                                Block(p + glm::vec2(std::cos(a), std::sin(a)) * 3.0f, 1.6f);
                            }
                    }
                    continue;
                case Ground::Road: PlaceTile(h, road, 0); break;
                case Ground::Lake: Add("hex_water", p, 0.0f, S, 3.9f); break;
                case Ground::Ice: Block(p, kHexWidth * 0.62f); continue; // (the client builds the snow and the wall)
                default: Add(sand ? "sand_hex" : "hex_grass", p, turn, S, 0.0f); break;
            }
            switch (ground(h)) {
                case Ground::Mountain: {
                    static const char* m[] = {"mountain_A_grass_trees", "mountain_B_grass", "mountain_C_grass_trees", "mountain_A_grass"};
                    if (crypt) { // bare rock, and only where it can be seen: next to the way through
                        bool edge = false;
                        for (int d = 0; d < 6; ++d) edge |= GroundAt(Neighbor(h, d)) == Ground::Cave;
                        if (edge) Add(m[1 + 2 * rng.Int(2)], p, turn, S, kHexWidth * 0.5f);
                        break;
                    }
                    if (sand) { // the Red Cliffs: bare sandstone
                        static const char* cliffs[] = {"cliff_A", "cliff_B", "cliff_C", "cliff_B"};
                        Add(cliffs[rng.Int(4)], p, turn, S, kHexWidth * 0.5f);
                        break;
                    }
                    Add(m[rng.Int(4)], p, turn, S, kHexWidth * 0.5f);
                    break;
                }
                case Ground::Cave: { // torches, fallen pillars and rubble along the walls; the halls' middles stay clear
                    bool open = true;
                    for (const HexCoord& hall : halls) open &= hexDist(h, hall) > 1.2f;
                    open &= hexDist(h, m_town) > 1.2f && glm::distance(p, m_chest) > 7.0f && glm::distance(p, m_crystal) > 7.0f;
                    if (!open) break;
                    const float roll = rng.Float();
                    if (tomb) { // the Buried Tomb: carved pillars, torches, sarcophagi and spilled gold
                        if (roll < 0.09f) Add("torch_lit", jitter(2.6f), 0.0f, 1.5f, 0.3f);
                        else if (roll < 0.16f) Add("pillar_decorated", jitter(2.2f), turn, 1.3f, 1.0f);
                        else if (roll < 0.20f) Add("trunk_large_B", jitter(2.0f), turn, 1.4f, 1.0f);
                        else if (roll < 0.24f) Add(rng.Int(2) ? "coin_stack_large" : "coin_stack_medium", jitter(2.4f), turn, 1.4f, 0.0f);
                        else if (roll < 0.28f) Add(rng.Int(2) ? "rubble_large" : "rubble_half", jitter(1.5f), turn, 1.0f, 1.8f);
                        break;
                    }
                    if (root) { // the Rootdeep: dead stumps and fallen roots, pale stones, a few witch-lights
                        if (roll < 0.07f) Add("torch_lit", jitter(2.6f), 0.0f, 1.5f, 0.3f);
                        else if (roll < 0.17f) Add(rng.Int(2) ? "tree_single_A_cut" : "tree_single_B_cut", jitter(2.2f), turn, S, 0.8f);
                        else if (roll < 0.23f) Add("resource_lumber", jitter(1.8f), turn, S, 1.2f);
                        else if (roll < 0.29f) Add(rng.Int(2) ? "rock_single_A" : "rock_single_C", jitter(2.0f), turn, S, 1.0f);
                        break;
                    }
                    if (roll < 0.10f) Add("torch_lit", jitter(2.6f), 0.0f, 1.5f, 0.3f);
                    else if (roll < 0.17f) Add("pillar", jitter(2.2f), turn, 1.2f, 1.0f);
                    else if (roll < 0.23f) Add(rng.Int(2) ? "rubble_large" : "rubble_half", jitter(1.5f), turn, 1.0f, 1.8f);
                    else if (roll < 0.27f) Add("column", jitter(2.5f), turn, 1.5f, 0.6f);
                    break;
                }
                case Ground::Hill: {
                    static const char* m[] = {"hills_A_trees", "hills_B_trees", "hills_C_trees", "hills_C"};
                    static const char* dune[] = {"dune_A", "dune_B", "dune_C", "dune_A"};
                    Add((sand ? dune : m)[rng.Int(4)], p, turn, S, kHexWidth * 0.45f);
                    break;
                }
                case Ground::Forest: {
                    if (sand) { // a stand of date palms
                        const int palms = 1 + rng.Int(3);
                        for (int i = 0; i < palms; ++i) Add(rng.Int(2) ? "palm_A" : "palm_B", jitter(2.8f), rng.Float() * 6.28f, 0.9f + 0.3f * rng.Float(), 0.7f);
                        break;
                    }
                    const float roll = rng.Float();
                    if (roll < 0.55f) Add(rng.Int(2) ? "trees_A_large" : "trees_B_large", p, turn, S, kHexWidth * 0.42f);
                    else if (roll < 0.85f) Add(rng.Int(2) ? "trees_A_medium" : "trees_B_medium", p, turn, S, kHexWidth * 0.32f);
                    else {
                        Add(rng.Int(2) ? "trees_A_small" : "trees_B_small", p, turn, S, kHexWidth * 0.22f);
                    }
                    break;
                }
                case Ground::Lake:
                    if (rng.Float() < 0.6f) Add(rng.Int(2) ? "waterlily_A" : "waterlily_B", jitter(2.0f), turn, S, 0.0f);
                    break;
                case Ground::Grass:
                    if (sand) {
                        if (h == clearing) { // the last caravan: tents, its packs, a fire
                            Add("tent", p + glm::vec2(-2.6f, -1.6f), 0.6f, S, 1.2f);
                            Add("tent", p + glm::vec2(2.4f, -2.2f), -0.5f, S, 1.2f);
                            Add("crate_A_big", p + glm::vec2(2.6f, 2.0f), 0.3f, S, 0.6f);
                            Add("sack", p + glm::vec2(-2.0f, 2.4f), 1.1f, S, 0.0f);
                            Add("torch_lit", p + glm::vec2(0.0f, 0.5f), 0.0f, 1.5f, 0.3f);
                            break;
                        }
                        const float roll = rng.Float();
                        const bool bones = m_region[Index(h)] == Region::Farms; // the Bone Fields: what's left of a caravan
                        const bool nearWater = [&] {
                            for (int d = 0; d < 6; ++d)
                                if (GroundAt(Neighbor(h, d)) == Ground::Lake) return true;
                            return false;
                        }();
                        if (nearWater && roll < 0.3f) Add(rng.Int(2) ? "waterplant_A" : "waterplant_B", jitter(2.5f), turn, S, 0.0f);
                        else if (bones && roll < 0.3f) {
                            static const char* wreck[] = {"wheelbarrow", "sack", "barrel", "tree_single_B_cut", "crate_B_small", "rubble_half"};
                            Add(wreck[rng.Int(6)], jitter(2.5f), turn, S, 0.6f);
                        } else if (roll < 0.06f) Add(rng.Int(3) ? "sandrock_A" : "sandrock_E", jitter(2.0f), turn, S, 1.0f);
                        else if (roll < 0.085f) Add(rng.Int(2) ? "tree_single_A_cut" : "tree_single_B_cut", jitter(2.0f), turn, S, 0.6f);
                        else if (roll < 0.10f) Add("sandrock_C", jitter(2.0f), turn, S, 1.0f);
                        break;
                    }
                    if (dark && h == farms) { // the hanged oak: one great dead tree, a lantern hung from it
                        Add("tree_single_B", p, turn, S * 1.6f, 1.6f);
                        Add("torch_lit", p + glm::vec2(2.2f, 1.0f), 0.0f, 1.4f, 0.3f);
                        break;
                    }
                    if (dark && h == clearing) { // a ring of standing stones
                        for (int i = 0; i < 6; ++i) {
                            const float a = float(i) * kSixth;
                            Add("rock_single_E", p + glm::vec2(std::cos(a), std::sin(a)) * 3.2f, a, S * 0.9f, 0.8f);
                        }
                        break;
                    }
                    if (m_region[Index(h)] == Region::Forest && hexDist(h, clearing) < 1.2f && !dark) {
                        if (h == clearing) {
                            Add("tent", p + glm::vec2(-2.5f, -1.5f), 0.6f, S, 1.2f);
                            Add("resource_lumber", p + glm::vec2(2.0f, 1.5f), 1.2f, S, 1.0f);
                        }
                        break;
                    }
                    {
                        const float roll = rng.Float();
                        const bool nearWater = [&] {
                            for (int d = 0; d < 6; ++d) {
                                const Ground g = GroundAt(Neighbor(h, d));
                                if (g == Ground::Lake || g == Ground::River) return true;
                            }
                            return false;
                        }();
                        if (nearWater && roll < 0.35f) Add(rng.Int(2) ? "waterplant_A" : "waterplant_B", jitter(2.5f), turn, S, 0.0f);
                        else if (roll < 0.10f) Add(rng.Int(2) ? "tree_single_A" : "tree_single_B", jitter(2.0f), turn, S, 0.9f);
                        else if (roll < 0.16f) Add(rng.Int(2) ? "trees_A_small" : "trees_B_small", p, turn, S, kHexWidth * 0.22f);
                        else if (roll < 0.21f) Add(rng.Int(3) ? "rock_single_A" : "rock_single_E", jitter(2.0f), turn, S, 1.0f);
                    }
                    break;
                case Ground::Town: {
                    // Buildings on the inner rings face the square; props on the outer ring.
                    const float d = hexDist(h, m_town);
                    const glm::vec2 toSquare = square - p;
                    const float face = std::atan2(toSquare.x, toSquare.y); // the model's front (+Z) towards the square
                    if (d < 1.2f && d > 0.2f) {
                        static const char* big[] = {"building_tavern_yellow", "building_blacksmith_yellow", "building_market_yellow",
                                                    "building_church_yellow", "building_barracks_yellow", "building_home_A_yellow"};
                        static const char* bigDark[] = {"building_tavern_green", "building_blacksmith_green", "building_market_green",
                                                        "building_lumbermill_green", "building_home_A_green", "building_home_B_green"};
                        static const char* bigSand[] = {"building_tavern_red", "building_blacksmith_red", "building_market_red",
                                                        "building_church_red", "building_tower_A_red", "building_home_A_red"};
                        const char* which = (sand ? bigSand : dark ? bigDark : big)[innerBuilding++ % 6];
                        const glm::vec2 door = p + glm::normalize(toSquare) * 3.6f;
                        const std::string_view w(which);
                        if (w.starts_with("building_tavern") && m_inn == glm::vec2(0.0f)) m_inn = p, m_innDoor = door;
                        if (w.starts_with("building_blacksmith") && m_smith == glm::vec2(0.0f)) m_smith = p, m_smithDoor = door;
                        if (w.starts_with("building_market") && m_shop == glm::vec2(0.0f)) m_shop = p, m_shopDoor = door;
                        Add(which, p, face, S, 2.7f);
                    } else if (d < 2.2f) {
                        static const char* homes[] = {"building_home_A_yellow", "building_home_B_yellow", "building_home_B_yellow",
                                                      "building_home_A_yellow", "building_windmill_yellow"};
                        static const char* homesDark[] = {"tent", "building_home_A_green", "tent", "building_home_B_green", "tent"};
                        static const char* homesSand[] = {"building_home_B_red", "tent", "building_home_A_red", "tent", "building_home_B_red"};
                        Add((sand ? homesSand : dark ? homesDark : homes)[townBuilding++ % 5], p, face, S, 2.6f);
                    } else {
                        static const char* props[] = {"barrel", "crate_A_big", "sack", "wheelbarrow", "crate_B_small", "flag_yellow"};
                        if (sand) { // Palmwell's edge: palms, packs and jars
                            static const char* stall[] = {"barrel", "crate_A_big", "sack", "crate_B_small"};
                            Add(stall[rng.Int(4)], jitter(2.8f), turn, S, 0.6f);
                            if (rng.Float() < 0.55f) Add(rng.Int(2) ? "palm_A" : "palm_B", jitter(2.5f), rng.Float() * 6.28f, 1.0f, 0.7f);
                            break;
                        }
                        if (dark) { // a camp at the forest's edge: stumps, logs and lanterns
                            static const char* camp[] = {"tree_single_A_cut", "resource_lumber", "barrel", "crate_A_big", "sack", "tree_single_B_cut"};
                            for (int i = 0; i < 2; ++i) Add(camp[rng.Int(6)], jitter(2.8f), turn + float(i), S, 0.6f);
                            if (rng.Float() < 0.35f) Add("torch_lit", jitter(2.5f), 0.0f, 1.4f, 0.3f);
                            break;
                        }
                        for (int i = 0; i < 2; ++i) Add(props[rng.Int(6)], jitter(2.8f), turn + float(i), S, 0.6f);
                        if (rng.Float() < 0.4f) Add(rng.Int(2) ? "tree_single_A" : "tree_single_B", jitter(2.5f), turn, S, 0.9f);
                    }
                    break;
                }
                case Ground::Ruins: {
                    const float d = hexDist(h, ruins);
                    if (sand) { // the Valley of Kings: the pyramid (the tomb's door in its south face), carved pillars, fallen stones
                        if (h == ruins) {
                            Add("pyramid", p, 0.0f, 1.0f, 0.0f);
                            for (const glm::vec2 o : {glm::vec2(-3.6f, -3.6f), glm::vec2(0.0f, -3.6f), glm::vec2(3.6f, -3.6f), glm::vec2(-3.6f, 0.0f),
                                                      glm::vec2(0.0f, 0.0f), glm::vec2(3.6f, 0.0f), glm::vec2(-3.6f, 3.4f), glm::vec2(0.0f, 3.0f), glm::vec2(3.6f, 3.4f)})
                                Block(p + o, 2.6f);
                        } else if (HexCenter(h).y > HexCenter(ruins).y + 4.0f && std::abs(HexCenter(h).x - HexCenter(ruins).x) < 9.0f) {
                            // (in front of the door: kept clear)
                        } else if (d < 1.2f) {
                            Add("pillar_decorated", jitter(1.5f), turn, 2.0f, 1.0f);
                            if (rng.Float() < 0.5f) Add("torch_lit", jitter(2.8f), 0.0f, 1.4f, 0.3f);
                        } else {
                            const float roll = rng.Float();
                            if (roll < 0.3f) Add("pillar_decorated", jitter(2.0f), turn, 1.6f, 1.0f);
                            else if (roll < 0.55f) Add(rng.Int(2) ? "rubble_large" : "rubble_half", p, turn, 1.0f, 2.2f);
                            else if (roll < 0.7f) Add("sandrock_C", jitter(2.0f), turn, S, 1.0f);
                            else if (roll < 0.8f) Add("column", jitter(2.5f), turn, 1.5f, 0.6f);
                        }
                        break;
                    }
                    if (dark) { // the witch's hollow: her crooked hut, a ring of stones and stumps, candles
                        if (h == ruins) {
                            Add("building_home_B_green", p, 0.4f, S * 1.05f, 2.6f);
                            Add("barrel_large", p + glm::vec2(3.8f, 2.6f), 0.0f, 1.3f, 0.8f);
                            Add("torch_lit", p + glm::vec2(-3.5f, 3.0f), 0.0f, 1.4f, 0.3f);
                        } else if (d < 1.2f) {
                            const float roll = rng.Float();
                            if (roll < 0.4f) Add(rng.Int(2) ? "rock_single_C" : "rock_single_A", jitter(2.0f), turn, S, 1.0f);
                            else if (roll < 0.7f) Add(rng.Int(2) ? "tree_single_A_cut" : "tree_single_B_cut", jitter(2.0f), turn, S, 0.8f);
                            else Add("torch_lit", jitter(2.5f), 0.0f, 1.3f, 0.3f);
                        } else if (rng.Float() < 0.5f) {
                            Add(rng.Int(2) ? "trees_A_small" : "trees_B_small", p, turn, S, kHexWidth * 0.22f);
                        }
                        break;
                    }
                    // Broken walls around the keep, pillars, rubble, torches; a chest at the heart.
                    if (h == ruins) {
                        Add("building_dirt", p, 0.0f, S, 0.0f);
                        Add("chest", p, 0.0f, 1.6f, 0.9f);
                        Add("banner_patternA_red", p + glm::vec2(0.0f, -3.0f), 0.0f, 1.6f, 0.0f);
                    } else if (d < 1.2f) {
                        const glm::vec2 out = glm::normalize(p - HexCenter(ruins));
                        const float yaw = std::atan2(out.x, out.y) + 1.5707963f; // walls run around the centre
                        static const char* walls[] = {"wall_broken", "wall_arched", "wall_half", "wall_broken"};
                        const char* w = walls[rng.Int(4)];
                        Add(w, p, yaw, 1.5f, 0.0f);
                        const glm::vec2 along(std::cos(yaw), -std::sin(yaw));
                        for (float t : {-2.2f, 0.0f, 2.2f}) Block(p + along * t, 1.0f);
                        Add("torch_lit", p - out * 2.5f + along * 3.5f, 0.0f, 1.4f, 0.4f);
                    } else {
                        const float roll = rng.Float();
                        if (roll < 0.35f) Add("pillar", jitter(2.0f), turn, 1.2f, 1.0f);
                        else if (roll < 0.6f) Add(rng.Int(2) ? "rubble_large" : "rubble_half", p, turn, 1.0f, 2.2f);
                        else if (roll < 0.75f) Add("column", jitter(2.5f), turn, 1.5f, 0.6f);
                        else if (roll < 0.85f) Add("building_destroyed", p, turn, S, 2.6f);
                    }
                    break;
                }
                case Ground::Farm: {
                    const float d = hexDist(h, farms);
                    if (h == farms) Add("building_windmill_yellow", p, 0.0f, S, 2.5f);
                    else if (d < 1.2f) Add("building_home_B_yellow", p, std::atan2((HexCenter(farms) - p).x, (HexCenter(farms) - p).y), S, 2.5f);
                    else if (rng.Float() < 0.7f) {
                        Add("building_grain", p, float(rng.Int(3)) * kSixth, S, 0.0f); // walk through the wheat
                        if (rng.Float() < 0.4f) Add("fence_wood_straight", p, float(rng.Int(6)) * kSixth, S, 0.0f);
                    } else {
                        Add(rng.Int(2) ? "sack" : "wheelbarrow", jitter(2.5f), turn, S, 0.6f);
                    }
                    break;
                }
                case Ground::Road:
                    // Torches along the roads near town (the client lights them).
                    if (hexDist(h, m_town) < 4.5f && hexDist(h, m_town) > 1.5f && rng.Float() < 0.5f) {
                        const float a = float(rng.Int(6)) * kSixth + 0.5f;
                        const glm::vec2 side = p + glm::vec2(std::cos(a), std::sin(a)) * 3.3f;
                        Add("torch_lit", side, 0.0f, 1.4f, 0.35f);
                    }
                    break;
                default: break;
            }
        }
    // The town square: a well in the middle.
    if (!crypt && !dark) Add(sand ? "building_well_red" : "building_well_yellow", square, 0.0f, S, 1.5f);
    if (dark) Add("resource_lumber", square, 0.6f, S, 1.2f), Add("torch_lit", square + glm::vec2(2.0f, 0.0f), 0.0f, 1.6f, 0.0f); // the camp's fire
    for (const Way& way : m_ways) { // the ways to the other zones: an arch across each road, two torches
        const glm::vec2 out = way.pos - square;
        const bool alongX = std::abs(out.x) > std::abs(out.y);
        Add("wall_arched", way.pos, alongX ? 1.5707963f : 0.0f, 1.4f, 0.0f);
        const glm::vec2 side = alongX ? glm::vec2(0.0f, 2.6f) : glm::vec2(2.6f, 0.0f);
        Add("torch_lit", way.pos + side, 0.0f, 1.5f, 0.0f);
        Add("torch_lit", way.pos - side, 0.0f, 1.5f, 0.0f);
    }
    if (crypt) { // torches at the stairs, by the boss's hall and round the treasure
        for (const glm::vec2 at : {m_gate + glm::vec2(-2.5f, -2.5f), m_gate + glm::vec2(-2.5f, 2.5f), m_bossHall + glm::vec2(0.0f, -9.0f), m_bossHall + glm::vec2(0.0f, 9.0f),
                                   m_chest + glm::vec2(2.2f, -1.0f), m_crystal + glm::vec2(2.0f, 1.5f)})
            Add("torch_lit", at, 0.0f, 1.5f, 0.3f);
        if (tomb) { // the Sun King's hall: carved pillars round his bier, gold banners
            for (int i = 0; i < 6; ++i) {
                const float a = float(i) * 1.0471976f;
                Add("pillar_decorated", m_bossHall + glm::vec2(std::cos(a), std::sin(a)) * 8.5f, a, 1.6f, 0.8f);
            }
            Add("banner_patternA_yellow", m_bossHall + glm::vec2(7.5f, -5.0f), -1.57f, 1.6f, 0.3f);
            Add("banner_patternA_yellow", m_bossHall + glm::vec2(7.5f, 5.0f), -1.57f, 1.6f, 0.3f);
            Add("coin_stack_large", m_chest + glm::vec2(-1.8f, 1.2f), 0.4f, 1.6f, 0.0f);
        } else if (root) { // the witch's hall: a ring of dead stumps round her
            for (int i = 0; i < 6; ++i) {
                const float a = float(i) * 1.0471976f;
                Add(i % 2 ? "tree_single_A_cut" : "tree_single_B_cut", m_bossHall + glm::vec2(std::cos(a), std::sin(a)) * 8.0f, a, S, 0.8f);
            }
        } else {
            Add("banner_patternA_red", m_bossHall + glm::vec2(7.5f, -5.0f), -1.57f, 1.6f, 0.3f);
            Add("banner_patternA_red", m_bossHall + glm::vec2(7.5f, 5.0f), -1.57f, 1.6f, 0.3f);
        }
    }

    m_min = HexCenter(0, 0) - glm::vec2(kHexWidth * 0.5f);
    m_max = HexCenter(kCols - 1, kRows - 1) + glm::vec2(kHexWidth);

    // Spatial grid of colliders (8 m cells)
    m_gridW = int(std::ceil((m_max.x - m_min.x) / 8.0f)) + 1;
    m_gridH = int(std::ceil((m_max.y - m_min.y) / 8.0f)) + 1;
    m_grid.assign(std::size_t(m_gridW * m_gridH), {});
    for (std::uint32_t i = 0; i < m_colliders.size(); ++i) {
        const Collider& col = m_colliders[i];
        const int x0 = std::max(0, int((col.pos.x - col.radius - 1.0f - m_min.x) / 8.0f));
        const int x1 = std::min(m_gridW - 1, int((col.pos.x + col.radius + 1.0f - m_min.x) / 8.0f));
        const int z0 = std::max(0, int((col.pos.y - col.radius - 1.0f - m_min.y) / 8.0f));
        const int z1 = std::min(m_gridH - 1, int((col.pos.y + col.radius + 1.0f - m_min.y) / 8.0f));
        for (int z = z0; z <= z1; ++z)
            for (int x = x0; x <= x1; ++x) m_grid[std::size_t(z * m_gridW + x)].push_back(i);
    }
    // Walkable hexes: nothing blocks the middle. Keep only the ones connected to the town square.
    m_walkMask.assign(n, 0);
    m_walkPoint.assign(n, glm::vec2(0.0f));
    for (int r = 0; r < kRows; ++r)
        for (int c = 0; c < kCols; ++c) {
            const glm::vec2 centre = HexCenter(c, r);
            m_walkPoint[Index({c, r})] = centre;
            for (int s = 0; s < 7; ++s) { // the middle, then six spots around it
                const float a = float(s) * kSixth + 0.5235988f;
                const glm::vec2 p = s == 0 ? centre : centre + glm::vec2(std::cos(a), std::sin(a)) * 3.3f;
                if (glm::distance(Resolve(p, kPlayerRadius), p) < 0.01f) {
                    m_walkMask[Index({c, r})] = 1;
                    m_walkPoint[Index({c, r})] = p;
                    break;
                }
            }
        }
    std::vector<std::uint8_t> reached(n, 0);
    std::vector<HexCoord> queue;
    if (m_walkMask[Index(m_town)]) queue.push_back(m_town), reached[Index(m_town)] = 1;
    for (std::size_t q = 0; q < queue.size(); ++q)
        for (int dir = 0; dir < 6; ++dir) {
            const HexCoord nb = Neighbor(queue[q], dir);
            if (InGrid(nb) && m_walkMask[Index(nb)] && !reached[Index(nb)]) reached[Index(nb)] = 1, queue.push_back(nb);
        }
    m_walkMask = reached;
    m_walkable = queue;
    m_innDoor = Resolve(m_innDoor, kPlayerRadius);
    m_smithDoor = Resolve(m_smithDoor, kPlayerRadius);
    m_shopDoor = Resolve(m_shopDoor, kPlayerRadius);
    m_giver = Resolve(TownSquare() + glm::vec2(4.5f, 3.5f), 0.9f); // (beside the well, or the camp's fire)
    for (Way& way : m_ways) way.pos = Resolve(way.pos, kPlayerRadius);
    if (sand) { // the Buried Tomb's door: in the pyramid's south face
        m_gate = Resolve(HexCenter(ruins) + glm::vec2(0.0f, 7.2f), kPlayerRadius);
        Add("torch_lit", m_gate + glm::vec2(-2.4f, -0.8f), 0.0f, 1.5f, 0.0f);
        Add("torch_lit", m_gate + glm::vec2(2.4f, -0.8f), 0.0f, 1.5f, 0.0f);
    } else if (!crypt) { // the dungeon's door (the crypt; in the Darkwood, the Rootdeep): an arch in the ruins, two torches beside it
        m_gate = WalkPoint(ruins);
        for (int d = 0; d < 6; ++d)
            if (const HexCoord nb = Neighbor(ruins, (d + 1) % 6); Walkable(nb) && GroundAt(nb) != Ground::Road) {
                m_gate = WalkPoint(nb);
                break;
            }
        Add("wall_arched", m_gate + glm::vec2(0.0f, -1.6f), 0.0f, 1.3f, 0.0f);
        Add("torch_lit", m_gate + glm::vec2(-2.4f, -1.2f), 0.0f, 1.5f, 0.0f);
        Add("torch_lit", m_gate + glm::vec2(2.4f, -1.2f), 0.0f, 1.5f, 0.0f);
    } else {
        m_gate = Resolve(m_gate, kPlayerRadius), m_chest = Resolve(m_chest, 1.0f), m_crystal = Resolve(m_crystal, 1.0f);
    }

    // Resource nodes: trees in the forest, rocks and ore by the hills and the ruins, herbs in the open.
    {
        Rng pick{seed * 2654435761u + 77u};
        const auto beside = [&](HexCoord h, Ground g) {
            for (int d = 0; d < 6; ++d)
                if (GroundAt(Neighbor(h, d)) == g) return true;
            return false;
        };
        for (const HexCoord& h : m_walkable) {
            if (crypt) break; // nothing grows down there
            if (RegionAt(h) == Region::Town || glm::distance(HexCenter(h), HexCenter(m_town)) < 30.0f) continue;
            const Ground g = GroundAt(h);
            if (g == Ground::Road || g == Ground::Bridge) continue;
            const float roll = pick.Float();
            const bool rocky = beside(h, Ground::Hill) || beside(h, Ground::Mountain);
            int kind = -1;
            if (g == Ground::Forest || beside(h, Ground::Forest)) kind = roll < 0.16f ? int(NodeKind::Tree) : roll < 0.20f ? int(NodeKind::Herb) : -1;
            else if (g == Ground::Ruins) kind = roll < 0.22f ? int(NodeKind::Ore) : roll < 0.30f ? int(NodeKind::Rock) : -1;
            else if (rocky) kind = roll < 0.16f ? int(NodeKind::Rock) : roll < 0.26f ? int(NodeKind::Ore) : -1;
            else kind = roll < 0.07f ? int(NodeKind::Herb) : roll < 0.10f ? int(NodeKind::Tree) : roll < 0.13f ? int(NodeKind::Rock) : -1;
            const float a = pick.Float() * 6.2831853f;
            if (kind < 0) continue;
            const glm::vec2 want = WalkPoint(h) + glm::vec2(std::cos(a), std::sin(a)) * 1.6f;
            m_nodes.push_back({NodeKind(kind), Resolve(want, 0.9f)});
        }
    }
}

glm::vec2 Zone::WayTo(Realm zone) const {
    for (const Way& w : m_ways)
        if (w.to == zone) return w.pos;
    return TravelGate();
}

const Zone::Way* Zone::WayNear(glm::vec2 pos, float range) const {
    for (const Way& w : m_ways)
        if (glm::distance(pos, w.pos) < range) return &w;
    return nullptr;
}

bool Zone::IsIceWall(HexCoord h) const {
    if (GroundAt(h) != Ground::Ice) return false;
    for (int d = 0; d < 6; ++d)
        if (const HexCoord nb = Neighbor(h, d); InGrid(nb) && GroundAt(nb) != Ground::Ice) return true;
    return false;
}

glm::vec2 Zone::SpawnPoint(std::uint32_t index) const {
    const glm::vec2 square = TownSquare();
    const float a = float(index % 12) * 0.5235988f;
    const float r = 3.5f + float(index / 12 % 3) * 1.4f;
    return Resolve(square + glm::vec2(std::sin(a), std::cos(a)) * r, kPlayerRadius);
}

glm::vec2 Zone::Resolve(glm::vec2 pos, float radius) const {
    for (int pass = 0; pass < 3; ++pass) {
        const int gx = std::clamp(int((pos.x - m_min.x) / 8.0f), 0, m_gridW - 1);
        const int gz = std::clamp(int((pos.y - m_min.y) / 8.0f), 0, m_gridH - 1);
        bool moved = false;
        for (std::uint32_t i : m_grid[std::size_t(gz * m_gridW + gx)]) {
            const Collider& c = m_colliders[i];
            const glm::vec2 d = pos - c.pos;
            const float min = c.radius + radius;
            const float d2 = glm::dot(d, d);
            if (d2 >= min * min) continue;
            const float len = std::sqrt(d2);
            pos = len > 1e-4f ? c.pos + d / len * min : c.pos + glm::vec2(min, 0.0f);
            moved = true;
        }
        if (!moved) break;
    }
    return glm::clamp(pos, m_min + glm::vec2(radius), m_max - glm::vec2(radius));
}

// ------------------------------------------------------------------------------------------
// Battle field
// ------------------------------------------------------------------------------------------
BattleField BattleField::Make(const Zone& zone, glm::vec2 centre, std::uint32_t seed) {
    BattleField f;
    f.centre = centre;
    Rng rng{seed * 2246822519u + 0x165667B1u};
    // Gentle rolling heights: two waves at random angles, plus a raised spot or two.
    const float a1 = rng.Float() * 6.283f, a2 = rng.Float() * 6.283f, p1 = rng.Float() * 6.283f, p2 = rng.Float() * 6.283f;
    glm::vec2 hills[3];
    for (glm::vec2& h : hills) h = glm::vec2(rng.Float() * 16.0f - 8.0f, rng.Float() * 16.0f - 8.0f);
    for (int j = 0; j < kSize; ++j)
        for (int i = 0; i < kSize; ++i) {
            const glm::vec2 local(float(i) - kHalf, float(j) - kHalf);
            const std::size_t k = std::size_t(Index(i, j));
            if (glm::length(local) > kBubbleRadius - 0.45f) continue; // round arena
            const glm::vec2 c = f.TileCentre(i, j);
            if (glm::distance(zone.Resolve(c, 0.45f), c) > 0.01f) { // something stands here: water is a gap, anything else an obstacle
                const Ground g = zone.GroundAt(zone.HexAt(c));
                if (g != Ground::River && g != Ground::Lake && g != Ground::Bridge) f.tile[k] = Obstacle;
                continue;
            }
            const float wave = std::sin(glm::dot(local, glm::vec2(std::cos(a1), std::sin(a1))) * 0.35f + p1) +
                               0.7f * std::sin(glm::dot(local, glm::vec2(std::cos(a2), std::sin(a2))) * 0.6f + p2);
            float bump = 0.0f; // a few raised knolls
            for (const glm::vec2& h : hills) bump += 1.6f * std::exp(-glm::dot(local - h, local - h) / 9.0f);
            f.height[k] = std::uint8_t(std::clamp(int(std::floor(0.9f + wave * 0.6f + bump)), 0, 3));
            f.tile[k] = Floor;
        }
    // A few rock pillars to fight around (never on the very middle).
    const int rocks = 7 + rng.Int(5);
    for (int n = 0, tries = 0; n < rocks && tries < 200; ++tries) {
        const int i = 1 + rng.Int(kSize - 2), j = 1 + rng.Int(kSize - 2);
        if (!f.IsFloor(i, j) || (std::abs(float(i) - kHalf) < 3.0f && std::abs(float(j) - kHalf) < 3.0f)) continue;
        f.tile[std::size_t(Index(i, j))] = Rock;
        ++n;
    }
    // Everyone must be able to reach everyone: keep the part of the floor connected to the middle
    // by steps of one height at most (the least agile unit's jump), easing a cliff where that is
    // the only way on, and dropping tiles cut off by water or walls.
    {
        std::array<bool, kSize * kSize> in{};
        std::vector<int> queue;
        int start = -1;
        float best = 1e9f;
        for (int k = 0; k < kSize * kSize; ++k) {
            const float d = glm::length(glm::vec2(float(k % kSize) - kHalf, float(k / kSize) - kHalf));
            if (f.tile[std::size_t(k)] == Floor && d < best) best = d, start = k;
        }
        if (start >= 0) in[std::size_t(start)] = true, queue.push_back(start);
        static const int di[] = {1, 0, -1, 0}, dj[] = {0, 1, 0, -1};
        std::size_t q = 0;
        for (;;) {
            for (; q < queue.size(); ++q) {
                const int t = queue[q];
                for (int d = 0; d < 4; ++d) {
                    const int ni = t % kSize + di[d], nj = t / kSize + dj[d];
                    if (!f.IsFloor(ni, nj) || in[std::size_t(Index(ni, nj))]) continue;
                    if (std::abs(int(f.height[std::size_t(Index(ni, nj))]) - int(f.height[std::size_t(t)])) > 1) continue;
                    in[std::size_t(Index(ni, nj))] = true;
                    queue.push_back(Index(ni, nj));
                }
            }
            bool eased = false; // a floor tile beside the connected part, behind a cliff: ease it
            for (std::size_t k = 0; k < queue.size() && !eased; ++k)
                for (int d = 0; d < 4 && !eased; ++d) {
                    const int t = queue[k], ni = t % kSize + di[d], nj = t / kSize + dj[d];
                    if (!f.IsFloor(ni, nj) || in[std::size_t(Index(ni, nj))]) continue;
                    const int h = f.height[std::size_t(t)], nh = f.height[std::size_t(Index(ni, nj))];
                    f.height[std::size_t(Index(ni, nj))] = std::uint8_t(nh > h ? h + 1 : h - 1);
                    in[std::size_t(Index(ni, nj))] = true;
                    queue.push_back(Index(ni, nj));
                    eased = true;
                }
            if (!eased) break;
        }
        for (int k = 0; k < kSize * kSize; ++k)
            if (f.tile[std::size_t(k)] == Floor && !in[std::size_t(k)]) f.tile[std::size_t(k)] = None;
    }
    return f;
}

bool BattleField::TileAt(glm::vec2 p, int& i, int& j) const {
    const glm::vec2 local = p - centre + glm::vec2(float(kSize) * 0.5f);
    i = int(std::floor(local.x));
    j = int(std::floor(local.y));
    return i >= 0 && j >= 0 && i < kSize && j < kSize;
}

} // namespace realms
