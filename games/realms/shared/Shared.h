#pragma once
// Ember Realms - code shared by the server, the client and the bots.
//
//   Protocol  : message types and a tiny binary writer/reader (little-endian, no padding)
//   Movement  : one deterministic step, run by the server (authority) and the client (prediction)
//   Zone      : the map (hex tiles, regions, river, roads, props, collision), generated identically on
//               every machine from a seed, so only positions ever travel over the network

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace realms {

// ------------------------------------------------------------------------------------------
// Constants
// ------------------------------------------------------------------------------------------
constexpr std::uint16_t kProtocolVersion = 33;
constexpr std::uint16_t kDefaultPort = 7777;
constexpr int kMaxPlayers = 256;         // hard cap (the target is 200: milestone 8)
constexpr int kTickRate = 30;            // simulation + input rate
constexpr float kTickDt = 1.0f / kTickRate;
constexpr int kSnapshotEvery = 2;        // a snapshot every 2 ticks = 15 a second
constexpr float kInterestRadius = 70.0f; // players farther than this aren't sent to you
constexpr int kSnapshotPlayers = 48;     // ...and at most this many of the nearest (your party always comes too)
constexpr float kWalkSpeed = 2.2f, kRunSpeed = 6.4f; // (a real walking pace: the heroes' walk is made for it)
constexpr float kPlayerRadius = 0.4f;
constexpr int kNameMax = 16, kChatMax = 120;
constexpr int kAccountNameMin = 3, kHeroesPerAccount = 6;

// Monsters and battle bubbles
constexpr float kMonsterRadius = 0.45f;
constexpr float kMonsterWalk = 1.5f, kMonsterChase = 4.2f; // chase: a little slower than a running player
constexpr float kAggroRange = 7.0f;   // a group notices players this close and gives chase...
constexpr float kLeashRange = 22.0f;  // ...but won't follow further than this from home
constexpr float kContactRange = 1.4f; // touching distance (centre to centre, plus the radii)
constexpr float kBubbleRadius = 12.0f; // the dome: 24 m across, a 24 x 24 tile battleground
constexpr float kRespawnSeconds = 40.0f;
constexpr float kSafeSeconds = 4.0f;  // after a battle, no new encounter for a moment
constexpr int kBattleMaxPlayers = 5;
constexpr int kWorldBossPlayers = 8; // (a world boss's bubble takes more)  // a bubble takes this many heroes; more are kept out

enum Channel : std::uint8_t { kReliable = 0, kUnreliable = 1, kChannelCount = 2 };

// How a hero looks (chosen when the character is made; looks only), packed into 64 bits:
//   byte 0: bit 0 no hat, bit 1 no cape, bits 2-3 the style of what they carry
//   byte 1: body (0 masculine, 1 feminine)     byte 2: hair style     byte 3: hair colour (0 = the class's own)
//   byte 4: facial hair                         byte 5: its colour     byte 6: eye colour     byte 7: skin tone
// Skin tone kSkinCustom: any colour, red, green and blue in bytes 2, 3 and 4 (the clay heroes have no hair).
using Look = std::uint64_t;
namespace look {
constexpr Look kNoHat = 1, kNoCape = 2, kMask = 0x10; // (byte 0, bit 4: wears their mask)
constexpr int kBodies = 2, kHairStyles = 6, kHairColors = 13, kBeards = 5, kEyeColors = 8, kSkins = 10;
constexpr int kSkinCustom = 0xFF;
// Height: byte 1's upper seven bits (the body takes bit 0). 0 = the standard 180 cm; otherwise 150 + that, in cm.
constexpr int kHeightMin = 160, kHeightMax = 200, kHeightStandard = 180;
inline int HeightCm(Look l) {
    const int v = int(l >> 9) & 0x7F;
    return v ? std::clamp(150 + v, kHeightMin, kHeightMax) : kHeightStandard;
}
inline float HeightScale(Look l) { return float(HeightCm(l)) / float(kHeightStandard); }
inline int Style(Look l) { return int(l >> 2) & 3; }
inline int Body(Look l) { return int(l >> 8) & 0xFF; }
inline int Hair(Look l) { return int(l >> 16) & 0xFF; }
inline int HairColor(Look l) { return int(l >> 24) & 0xFF; }
inline int Beard(Look l) { return int(l >> 32) & 0xFF; }
inline int BeardColor(Look l) { return int(l >> 40) & 0xFF; }
inline int Eyes(Look l) { return int(l >> 48) & 0xFF; }
inline int Skin(Look l) { return int(l >> 56) & 0xFF; }
struct Parts {
    bool hat = true, cape = true;
    int style = 0, body = 0, hair = 0, hairColor = 0, beard = 0, beardColor = 0, eyes = 0, skin = 0;
    std::uint32_t skinRgb = 0; // 0xRRGGBB, when skin is kSkinCustom
    bool mask = false;         // wears their painted mask (see MaskArt)
    int height = kHeightStandard; // cm
};
inline Parts SplitBase(Look l) {
    if (Skin(l) == kSkinCustom)
        return {!(l & kNoHat), !(l & kNoCape), Style(l), Body(l) % kBodies, 0, 0, 0, BeardColor(l) % kHairColors, Eyes(l) % kEyeColors, kSkinCustom,
                std::uint32_t((Hair(l) << 16) | (HairColor(l) << 8) | Beard(l))};
    return {!(l & kNoHat), !(l & kNoCape), Style(l), Body(l) % kBodies, Hair(l) % kHairStyles, HairColor(l) % kHairColors,
            Beard(l) % kBeards, BeardColor(l) % kHairColors, Eyes(l) % kEyeColors, Skin(l) % kSkins};
}
inline Parts Split(Look l) {
    Parts p = SplitBase(l);
    p.mask = (l & kMask) != 0;
    p.height = HeightCm(l);
    return p;
}
inline Look Join(const Parts& p) {
    const bool custom = p.skin == kSkinCustom;
    const Look b2 = custom ? (p.skinRgb >> 16) & 0xFF : Look(p.hair), b3 = custom ? (p.skinRgb >> 8) & 0xFF : Look(p.hairColor),
               b4 = custom ? p.skinRgb & 0xFF : Look(p.beard);
    return Look((p.hat ? 0 : 1) | (p.cape ? 0 : 2) | ((p.style & 3) << 2) | (p.mask ? kMask : 0)) | (Look(p.body & 1) << 8) |
           (p.height == kHeightStandard ? 0 : Look(std::clamp(p.height, kHeightMin, kHeightMax) - 150) << 9) | (b2 << 16) | (b3 << 24) | (b4 << 32) |
           (Look(p.beardColor) << 40) | (Look(p.eyes) << 48) | (Look(p.skin & 0xFF) << 56);
}
} // namespace look

// A hero's mask: a 16 x 16 grid of squares over the face, each one of 16 colours the player mixes
// themselves. Sent as 48 bytes of palette (r, g, b x 16) then 128 bytes of squares (two to a byte, left
// one in the low half), rows from the top.
struct MaskArt {
    static constexpr int kSize = 16, kColors = 16;
    static constexpr std::size_t kBytes = kColors * 3 + kSize * kSize / 2;
    std::array<std::uint32_t, kColors> palette{}; // 0xRRGGBB
    std::array<std::uint8_t, kSize * kSize> cell{}; // palette index, row by row from the top
    static MaskArt Default() {
        MaskArt m;
        static const std::uint32_t colors[kColors] = {0xF2EEE6, 0x1E1C1C, 0xC0392B, 0xE67E22, 0xF1C40F, 0x27AE60, 0x2E86C1, 0x8E44AD,
                                                      0xEC87BF, 0x7B4A2A, 0x95A5A6, 0x5D6D7E, 0x16A085, 0xA9DFBF, 0xF5CBA7, 0x000000};
        std::copy(std::begin(colors), std::end(colors), m.palette.begin());
        // a plain mask with two dark eye slits
        for (int y = 6; y <= 7; ++y)
            for (int x : {3, 4, 5, 10, 11, 12}) m.cell[std::size_t(y * kSize + x)] = 1;
        return m;
    }
    void Write(std::uint8_t* out) const {
        for (int i = 0; i < kColors; ++i) out[i * 3] = std::uint8_t(palette[std::size_t(i)] >> 16), out[i * 3 + 1] = std::uint8_t(palette[std::size_t(i)] >> 8), out[i * 3 + 2] = std::uint8_t(palette[std::size_t(i)]);
        for (std::size_t i = 0; i < cell.size(); i += 2) out[kColors * 3 + i / 2] = std::uint8_t((cell[i] & 15) | ((cell[i + 1] & 15) << 4));
    }
    static MaskArt Read(const std::uint8_t* in) {
        MaskArt m;
        for (int i = 0; i < kColors; ++i) m.palette[std::size_t(i)] = (std::uint32_t(in[i * 3]) << 16) | (std::uint32_t(in[i * 3 + 1]) << 8) | in[i * 3 + 2];
        for (std::size_t i = 0; i < m.cell.size(); i += 2) m.cell[i] = in[kColors * 3 + i / 2] & 15, m.cell[i + 1] = in[kColors * 3 + i / 2] >> 4;
        return m;
    }
    std::string Hex() const { // (for the client's saved heroes)
        std::uint8_t b[kBytes];
        Write(b);
        static const char* digits = "0123456789abcdef";
        std::string s;
        for (std::uint8_t v : b) s += digits[v >> 4], s += digits[v & 15];
        return s;
    }
    static MaskArt FromHex(std::string_view s) {
        if (s.size() != kBytes * 2) return Default();
        std::uint8_t b[kBytes];
        const auto nib = [](char c) { return std::uint8_t(c >= 'a' ? c - 'a' + 10 : c >= 'A' ? c - 'A' + 10 : c - '0'); };
        for (std::size_t i = 0; i < kBytes; ++i) b[i] = std::uint8_t((nib(s[i * 2]) << 4) | nib(s[i * 2 + 1]));
        return Read(b);
    }
    bool operator==(const MaskArt&) const = default;
};

// Health carries over from battle to battle: sleep at the inn in town (free) or drink potions.
constexpr float kDoorRange = 2.6f;  // how near a building's door you must stand to go inside
constexpr int kPotionPrice = 12;    // gold, at the inn
constexpr int kPotionsStart = 2, kPotionsMax = 5;
// Buildings you can go inside (each is its own little area with its own menu).
enum class Place : std::uint8_t { World = 0, Inn = 1, Smith = 2, Shop = 3 };
// Rest, BuyPotion: inside the inn. Craft (arg = recipe): inside the place the recipe names.
// Enter (arg = Place): at its door. Gather (arg = resource node): standing next to it.
// Descend: at the crypt's door in the ruins. Ascend: at the stairs or the crystal down there. OpenChest: the boss's treasure.
enum class WorldAction : std::uint8_t { Rest = 0, BuyPotion = 1, DrinkPotion = 2, Enter = 3, Leave = 4, Gather = 5, Craft = 6, Descend = 7, Ascend = 8, OpenChest = 9, Travel = 10, Buy = 11, Quest = 12 };
// Quest (arg = quest id | QuestOp << 8): Accept or Claim standing by the town's quest-giver; Abandon anywhere.
// Buy (arg = item id): inside the shop, one of the things on its shelves (Msg::Shop says which).
// The maps: the valley, and the dungeon under its ruins (another map altogether, with its own skeletons,
// a boss at the far end guarding a chest, and beyond it a crystal that carries you back to the surface).
// The Darkwood is a zone of its own (milestone 9): another server, reached through the Thornwood Gate in the
// valley's west wall; the server hands you over (Msg::Travel) and the game reconnects you there.
// Day and night: one day every kDaySeconds of real time (an hour every 100 seconds), the same for everyone, from the
// server's clock. At night (8 pm to 5 am) the skeletons on the surface are a level tougher, see further, and drop more.
constexpr std::int64_t kDaySeconds = 2400;
inline float DayFraction(std::int64_t unixSeconds) { // 0 midnight, 0.25 six in the morning, 0.5 noon
    const std::int64_t r = ((unixSeconds % kDaySeconds) + kDaySeconds) % kDaySeconds;
    return float(r) / float(kDaySeconds);
}
inline bool IsNight(float day) { return day >= 20.0f / 24.0f || day < 5.0f / 24.0f; }

enum class Realm : std::uint8_t { Valley = 0, Crypt = 1, Darkwood = 2, Rootdeep = 3, Sunscar = 4, Tomb = 5, Count = 6 };
// A zone's own map (not the dungeon under it): the valley, the Darkwood, the Sunscar (the desert).
constexpr bool IsSurface(Realm r) { return r == Realm::Valley || r == Realm::Darkwood || r == Realm::Sunscar; }
// Each zone's dungeon: the Sunken Crypt under the valley's Old Keep, the Rootdeep under the Darkwood's Witch's Hollow,
// the Buried Tomb under the Sunscar's Valley of Kings.
constexpr Realm Below(Realm zone) { return zone == Realm::Darkwood ? Realm::Rootdeep : zone == Realm::Sunscar ? Realm::Tomb : Realm::Crypt; }
constexpr Realm Above(Realm dungeon) { return dungeon == Realm::Rootdeep ? Realm::Darkwood : dungeon == Realm::Tomb ? Realm::Sunscar : Realm::Valley; }
constexpr Realm HomeZone(Realm r) { return IsSurface(r) ? r : Above(r); } // the zone (and its server) a map belongs to
inline Realm RealmOf(std::uint8_t r) { return Realm(r < std::uint8_t(Realm::Count) ? r : 0); }
const char* BossName(Realm dungeon); // "The Bone King", "The Hollow Witch", "The Sun King"
constexpr std::uint16_t kDarkwoodPort = 7778, kSunscarPort = 7779; // where each zone's server listens, by default
constexpr std::uint16_t ZonePort(Realm zone) { return zone == Realm::Darkwood ? kDarkwoodPort : zone == Realm::Sunscar ? kSunscarPort : kDefaultPort; }
const char* ZoneKey(Realm zone);               // "valley", "darkwood", "sunscar" (the server's --zone)
std::optional<Realm> ZoneFromKey(std::string_view key);
// The roads between zones: the valley <-> the Darkwood <-> the Sunscar.
constexpr bool Neighbours(Realm a, Realm b) {
    return (a == Realm::Valley && b == Realm::Darkwood) || (a == Realm::Darkwood && (b == Realm::Valley || b == Realm::Sunscar)) || (a == Realm::Sunscar && b == Realm::Darkwood);
}
const char* RealmName(Realm r);
constexpr float kGateRange = 3.2f;          // how near a door, the stairs, the chest or the crystal you must stand
constexpr float kBossRespawnSeconds = 240.0f, kCryptRespawnSeconds = 150.0f;

// Resources: trees, rocks, ore veins and herbs stand in the wilds. Gathering one empties it; it grows back.
enum class Mat : std::uint8_t { Wood = 0, Stone = 1, Iron = 2, Herb = 3, Bone = 4, Ember = 5, Count = 6 }; // Bone, Ember: dropped by skeletons
const char* MatName(Mat m);
enum class NodeKind : std::uint8_t { Tree = 0, Rock = 1, Ore = 2, Herb = 3, Count = 4 };
const char* NodeName(NodeKind k);  // "Tree"
const char* NodeVerb(NodeKind k);  // "Chop"
Mat NodeGives(NodeKind k);
float NodeRespawnSeconds(NodeKind k);
constexpr float kGatherRange = 2.8f;
struct ResourceNode {
    NodeKind kind;
    glm::vec2 pos;
};
constexpr std::uint8_t kEliteBit = 0x80, kBossBit = 0x40; // on a monster's kind byte in snapshots (both: the world boss)


enum class Msg : std::uint8_t {
    // client -> server
    // An account first (see Crypto.h): Hello -> Challenge -> Login -> Heroes; then a hero: HeroPlay -> Welcome.
    Hello = 1,   // u16 version, str account
    Login = 8,   // u8 mode (0 = log in: 32-byte proof; 1 = make the account: its 32-byte key)
    HeroCreate = 9, // str name, u8 class, u32 look (low half), u32 look (high half), 6 x u8 abilities, MaskArt (176 bytes)
    HeroDelete = 40, // u8 index (in the Heroes list)
    HeroEdit = 41,   // u8 index, u32 + u32 look, MaskArt (176 bytes): a new look for a hero
    HeroPlay = 42,   // u8 index: into the realm as that hero
    LeaveWorld = 43, // back out of the realm to your heroes (staying logged in)
    PartyAct = 47,   // u8 action (PartyAction), str name (Invite, Kick, Lead: whom)
    Input = 2,   // u8 count, then count x {u32 seq, i8 dx, i8 dz, u8 flags} (newest first, redundancy)
    Chat = 3,    // u8 channel (ChatChannel: Say, Party or Whisper), str to (a whisper: their hero's name), str text
    BattleAct = 4, // u8 action (BattleAction), u8 i, u8 j (Move; EndTurn: i = facing, 255 = automatic), u8 side, u16 id (Attack)
    SpendPoint = 5, // u8 stat (Stat): put one unspent stat point into it
    ItemAct = 6,    // u8 action (ItemAction), u8 arg (bag index, or slot for Unequip)
    WorldAct = 7,   // u8 action (WorldAction), u16 arg
    // server -> client
    Welcome = 10,    // u16 yourId, u32 tick, f32 x, f32 z
    Reject = 11,     // str reason
    PlayerInfo = 12, // u16 id, str name, u8 class, u8 level, u32 + u32 look, MaskArt (176 bytes), u8 head, u8 main hand, u8 off hand, u8 feet (item ids; sent again when they level up or change them)
    PlayerLeft = 13, // u16 id
    Snapshot = 14,   // u32 tick, u32 ackSeq, f32 x, f32 z (you), u16 yourBattle (0 = none),
                     // u16 n, n x {u16 id, pos x, pos z, u8 yaw, u8 speed}            (players near you; pos = i16, 1/64 m)
                     // u16 m, m x {u16 id, u8 kind, pos x, pos z, u8 yaw, u8 speed} (monsters near you)
    ChatOut = 15,    // u8 channel (ChatChannel), u16 fromId (0 = the realm itself), str name (who said it; a whisper you sent: to whom), str text
    BattleStart = 16, // u16 battle, f32 x, f32 z, f32 radius, u8 n, n x {u8 side, u16 id}
    BattleJoin = 17,  // u16 battle, u8 side, u16 id (side 0 = player, 1 = monster)
    BattleEnd = 18,   // u16 battle, u8 result (BattleResult)
    // to the fighters of one battle only (see Battle.h):
    BattleState = 19, // u16 battle, u8 n, n x {u8 side, u16 id, u8 kind, u8 level, u8 i, u8 j, u8 facing, i16 hp, i16 maxHp,
                      //                        u8 potions, u8 alive, i16 physAttack, i16 magicAttack, i16 physDefense, i16 magicDefense,
                      //                        u8 speed, u8 move, u8 jump, u8 range, u8 magic}
    BattleTurn = 20,  // u16 battle, u8 side, u16 id, f32 secondsLeft, u8 moved, u8 acted, u8 n, n x {u8 side, u16 id} (next turns)
    BattleMoved = 21, // u16 battle, u8 side, u16 id, u8 facing, u8 n, n x {u8 i, u8 j}
    BattleHit = 22,   // u16 battle, attacker {u8, u16}, target {u8, u16}, i16 damage, i16 hpLeft, u8 flags (HitFlags), u8 attackerFacing
    BattleHeal = 23,  // u16 battle, u8 side, u16 id, i16 amount, i16 hp, u8 potionsLeft
    BattleFace = 24,  // u16 battle, u8 side, u16 id, u8 facing
    Progress = 25,    // (to you) u8 level, u32 xp, u32 xpForNext, u8 points, 6 x u8 spent (by Stat), u16 xpJustGained, u8 levelsJustGained
    BattleLeft = 26,  // (to all) u16 battle, u16 playerId: escaped over the edge
    Inventory = 27,   // (to you) u32 gold, 11 x u8 equipped item (by ItemSlot; 0 = none), u8 n, n x u8 bag items,
                      //          u16 goldJustFound, u8 k, k x u8 itemsJustFound,
                      //          6 x u16 materials (by Mat), u8 tools (bit per Tool), 6 x u8 materialsJustFound
    Nodes = 28,       // (on joining) u16 n, then n bits (bytes, low bit first): 1 = that resource node is gathered out
    NodeState = 29,   // (to all) u16 node, u8 there (1 = grown back, 0 = just gathered)
    Where = 30,       // (to you) u8 place (Place): you went inside a building, or back out
    RealmIs = 31,     // (to you) u8 realm (Realm), f32 x, f32 z, u8 chestKey (1 = you may open the boss's chest)
    Challenge = 44,   // (to you, after Hello) u8 known (1 = the account exists: log in; 0 = it's free: make it), 16-byte salt, 16-byte nonce
    Heroes = 45,      // (to you, logged in) str account, u8 pick (index to select; 255 = keep yours), u8 n,
                      //   n x {str name, u8 class, u8 level, u32 + u32 look, MaskArt (176 bytes), u8 head, u8 main, u8 off, u8 feet, u8 needsLook}
    Notice = 46,      // (to you) str text: something you asked for couldn't be done (you stay connected)
    Secure = 50,      // (to the server, first) u16 version, 32-byte one-time public key: see Secure.h. Everything after is sealed.
    Arrive = 53,      // (to the server, after Secure) 16-byte ticket: coming over from another zone (instead of Hello and Login)
    PartyInvite = 48, // (to you) u16 fromId, str fromName: asks you into their party (answer with PartyAct Accept / Decline)
    SecureOk = 51,    // (to you) the server's 32-byte public key, its 32-byte one-time key, a 16-byte check
    WorldBoss = 58,   // (to everyone in the zone) u8 phase (0 none, 1 coming, 2 up), f32 x, f32 z, u16 seconds left (to rising, or
                      // to leaving), u16 hp, u16 max hp, u8 heroes fighting it now: the zone's world boss (see WorldBossName)
    Clock = 57,       // (to you, on joining) u32 the server's clock (seconds since 1970, low 32 bits): the realm's time of day
    BattleSkill = 56, // (to the fighters) u16 battle, u8 side, u16 id, u8 slot: a class ability is used (its hits and heals follow)
    Quests = 55,      // (to you, on joining and on any change) u8 n, n x {u8 id, u8 state (QuestState), u16 count}: your quests taken
    Shop = 54,        // (to you, inside the shop) u32 seconds to the next restock, u8 n, n x u8 item id: what's on its shelves
    Travel = 52,      // (to you) u8 realm, str host ("" = the same one), u16 port, 16-byte ticket: go there and Arrive
    Party = 49,       // (to each member, on any change and once a second) u16 leader (0 = no party), u8 n,
                      //   n x {u16 id, str name, u8 class, u8 level, i16 hp, i16 maxHp, pos x, pos z, u8 realm, u16 battle}
};

enum class MonsterKind : std::uint8_t { Warrior = 0, Minion = 1, Rogue = 2, Mage = 3, Wolf = 4, Spider = 5, Scorpion = 6, Mummy = 7, Count = 8 };
constexpr int kSkeletonKinds = 4; // Warrior to Mage: the skeletons (then the Darkwood's beasts, and the Sunscar's)
// Beasts: their own models, no weapons (the mummy is a skeleton under its wrappings: the warrior's model, bound in linen).
constexpr bool IsBeast(MonsterKind k) { return k == MonsterKind::Wolf || k == MonsterKind::Spider || k == MonsterKind::Scorpion; }
// World bosses: now and then a giant rises in each zone, its wounds kept from fight to fight until the realm brings it
// down: the valley's Bone Colossus (a skeleton warrior), the Darkwood's Old Greymaw (a wolf), the Sunscar's Sand Emperor
// (a scorpion).
const char* WorldBossName(Realm zone);
MonsterKind WorldBossKind(Realm zone);
inline MonsterKind MonsterKindOf(std::uint8_t kind) { return MonsterKind(kind < std::uint8_t(MonsterKind::Count) ? kind : 0); }
const char* MonsterName(MonsterKind k);

enum class BattleResult : std::uint8_t { Won = 0, Abandoned = 1, Lost = 2 };

enum class CharacterClass : std::uint8_t { Knight = 0, Barbarian = 1, Mage = 2, Rogue = 3, Archer = 4, Count = 5 };
const char* ClassName(CharacterClass c);

enum InputFlags : std::uint8_t { kRun = 1 };

// Chat: Say reaches everyone in the realm, Party your party, Whisper one hero; System lines come from the realm.
enum class ChatChannel : std::uint8_t { Say = 0, Party = 1, Whisper = 2, WhisperSent = 3, System = 4 };
// Parties: up to kPartyMax heroes (a battle's worth) who see each other on the map wherever they are, talk in
// their own channel, and earn kPartyBonusPercent more experience from battles they win together.
enum class PartyAction : std::uint8_t { Invite = 0, Accept = 1, Decline = 2, Leave = 3, Kick = 4, Lead = 5 };
constexpr int kPartyMax = 5, kPartyBonusPercent = 10;
constexpr float kInviteSeconds = 60.0f;

// ------------------------------------------------------------------------------------------
// Binary messages
// ------------------------------------------------------------------------------------------
class Writer {
public:
    explicit Writer(Msg type) { U8(std::uint8_t(type)); }
    void U8(std::uint8_t v) { m_data.push_back(v); }
    void I8(std::int8_t v) { m_data.push_back(std::uint8_t(v)); }
    void U16(std::uint16_t v) { Raw(&v, 2); }
    void I16(std::int16_t v) { Raw(&v, 2); }
    void U32(std::uint32_t v) { Raw(&v, 4); }
    void F32(float v) { Raw(&v, 4); }
    void Pos(float v) { I16(std::int16_t(std::clamp(std::lround(v * 64.0f), -32767l, 32767l))); } // a world position to 1/64 m (within 512 m)
    void Str(std::string_view s, std::size_t max = 255) {
        const std::size_t n = std::min(s.size(), std::min<std::size_t>(max, 255));
        U8(std::uint8_t(n));
        Raw(s.data(), n);
    }
    const std::vector<std::uint8_t>& Data() const { return m_data; }

private:
    void Raw(const void* p, std::size_t n) { // little-endian hosts only (x86, ARM): fine for this project
        const auto* b = static_cast<const std::uint8_t*>(p);
        m_data.insert(m_data.end(), b, b + n);
    }
    std::vector<std::uint8_t> m_data;
};

class Reader {
public:
    Reader(const std::uint8_t* data, std::size_t size) : m_p(data), m_end(data + size) {}
    bool Ok() const { return m_ok; }
    std::uint8_t U8() { std::uint8_t v = 0; Raw(&v, 1); return v; }
    std::int8_t I8() { std::int8_t v = 0; Raw(&v, 1); return v; }
    std::uint16_t U16() { std::uint16_t v = 0; Raw(&v, 2); return v; }
    std::int16_t I16() { std::int16_t v = 0; Raw(&v, 2); return v; }
    std::uint32_t U32() { std::uint32_t v = 0; Raw(&v, 4); return v; }
    float F32() { float v = 0; Raw(&v, 4); return v; }
    float Pos() { return float(I16()) / 64.0f; }
    std::string Str() {
        const std::size_t n = U8();
        if (!m_ok || std::size_t(m_end - m_p) < n) { m_ok = false; return {}; }
        std::string s(reinterpret_cast<const char*>(m_p), n);
        m_p += n;
        return s;
    }

private:
    void Raw(void* out, std::size_t n) {
        if (!m_ok || std::size_t(m_end - m_p) < n) { m_ok = false; return; }
        std::memcpy(out, m_p, n);
        m_p += n;
    }
    const std::uint8_t* m_p;
    const std::uint8_t* m_end;
    bool m_ok = true;
};

// Names: printable ASCII, trimmed, 1..16 characters.
std::string CleanName(std::string_view raw);
// An account name: letters, digits, _ - . only, 3 to 16 of them ("" if it isn't one).
std::string CleanAccount(std::string_view raw);
std::string CleanChat(std::string_view raw);

// ------------------------------------------------------------------------------------------
// Movement (deterministic: same inputs -> same result on every machine)
// ------------------------------------------------------------------------------------------
struct MoveInput {
    std::uint32_t seq = 0;
    std::int8_t dx = 0, dz = 0; // world-space direction * 127
    std::uint8_t flags = 0;
};

struct MoveState {
    glm::vec2 pos{0.0f}; // x, z on the ground
    float yaw = 0.0f;    // radians, 0 = facing -Z (Ember's forward)
    float speed = 0.0f;  // m/s this tick (for animation)
    bool locked = false; // inside a battle bubble: can't walk
};

class Zone;
void StepMove(MoveState& s, const MoveInput& in, const Zone& zone);

// ------------------------------------------------------------------------------------------
// Zone
// ------------------------------------------------------------------------------------------
// What each hex is, for collision, the minimap and placement.
enum class Ground : std::uint8_t { Grass, Forest, River, Lake, Mountain, Hill, Road, Bridge, Town, Ruins, Farm, Cave, Ice };

// Named areas: entering one shows its name.
enum class Region : std::uint8_t { Meadows, Town, River, Forest, Ruins, Farms, Lake, Mountains, Depths, Frostwall, Count };
// (each zone names them its own way: the Darkwood's Ruins are the Witch's Hollow, the Sunscar's the Valley of Kings)
const char* RegionName(Region r, Realm realm = Realm::Valley);

// Something the client draws. `asset` indexes Zone::Assets().
struct Prop {
    std::uint16_t asset;
    glm::vec2 pos;
    float yaw = 0.0f;
    float scale = 1.0f;
    float y = 0.0f; // height above the ground plane
};
struct Collider {
    glm::vec2 pos;
    float radius;
};

struct HexCoord {
    int c = 0, r = 0;
    bool operator==(const HexCoord&) const = default;
};

class Zone {
public:
    static constexpr float kHexScale = 4.0f;                 // KayKit hexes are 2 units across: 8 m in the game
    static constexpr float kHexWidth = 2.0f * kHexScale;     // flat side to flat side (x)
    static constexpr float kHexRow = 1.7320508f * kHexScale; // row spacing (z)
    static constexpr int kCols = 56, kRows = 65; // about 450 m square; the valley is a rough circle in it, walled with ice
    static constexpr float kRimRadius = 185.0f;  // the valley's radius, on average (it wanders 13% either way)

    explicit Zone(std::uint32_t seed = 1337, Realm realm = Realm::Valley);
    Realm Which() const { return m_realm; }

    // Hex grid: pointy-top, odd rows shifted half a hex east. Directions (edges) 0..5 =
    // east, south-east, south-west, west, north-west, north-east ("south" = +Z, towards the camera).
    glm::vec2 HexCenter(int col, int row) const;
    glm::vec2 HexCenter(HexCoord h) const { return HexCenter(h.c, h.r); }
    HexCoord HexAt(glm::vec2 pos) const;
    static HexCoord Neighbor(HexCoord h, int dir);
    static bool InGrid(HexCoord h) { return h.c >= 0 && h.r >= 0 && h.c < kCols && h.r < kRows; }

    Ground GroundAt(HexCoord h) const { return InGrid(h) ? m_ground[Index(h)] : Ground::Mountain; }
    // The edges a road / the river crosses on this hex (bit e = edge e: 0 = E, 1 = SE, 2 = SW, 3 = W, 4 = NW, 5 = NE).
    std::uint8_t RoadEdges(HexCoord h) const { return InGrid(h) ? m_roadEdges[Index(h)] : 0; }
    std::uint8_t RiverEdges(HexCoord h) const { return InGrid(h) ? m_riverEdges[Index(h)] : 0; }
    Region RegionAt(HexCoord h) const { return InGrid(h) ? m_region[Index(h)] : Region::Mountains; }
    Region RegionAt(glm::vec2 pos) const { return RegionAt(HexAt(pos)); }
    bool Walkable(HexCoord h) const { return InGrid(h) && m_walkMask[Index(h)]; } // can stand in it, reachable from town
    // Shortest chain of walkable hexes from `from` to `to` (both included); empty if there is none.
    std::vector<HexCoord> FindPath(HexCoord from, HexCoord to) const;
    glm::vec2 WalkPoint(HexCoord h) const { return InGrid(h) ? m_walkPoint[Index(h)] : HexCenter(h); } // a free spot in it

    // The valley's edge: ice from here out (its wall stands on the first ring of ice hexes).
    bool IsIce(HexCoord h) const { return GroundAt(h) == Ground::Ice || !InGrid(h); }
    bool IsIceWall(HexCoord h) const; // an ice hex with open ground beside it
    glm::vec2 Min() const { return m_min; }
    glm::vec2 Max() const { return m_max; }
    glm::vec2 SpawnPoint(std::uint32_t index) const; // spread around the town square
    glm::vec2 TownSquare() const { return HexCenter(m_town); }
    glm::vec2 Inn() const { return m_inn; }         // the tavern on the square: sleep here to heal
    glm::vec2 InnDoor() const { return m_innDoor; } // a free spot in front of it
    glm::vec2 Smith() const { return m_smith; }     // the blacksmith's, also on the square
    glm::vec2 SmithDoor() const { return m_smithDoor; }
    glm::vec2 Shop() const { return m_shop; }       // the market on the square: buy gear
    glm::vec2 Giver() const { return m_giver; }     // where the quest-giver stands, on the square
    glm::vec2 Building(Place p) const { return p == Place::Smith ? m_smith : p == Place::Shop ? m_shop : m_inn; }
    glm::vec2 Door(Place p) const { return p == Place::Smith ? m_smithDoor : p == Place::Shop ? m_shopDoor : m_innDoor; }
    const std::vector<ResourceNode>& Nodes() const { return m_nodes; }
    // The valley: the crypt's door in the ruins. The crypt: the stairs back up, where you arrive.
    glm::vec2 Gate() const { return m_gate; }
    // The roads out to the other zones, each through a gap in the wall with an arch (the valley: west, to the
    // Darkwood; the Darkwood: south to the valley and east to the Sunscar; the Sunscar: west, to the Darkwood).
    struct Way {
        glm::vec2 pos;
        Realm to;
    };
    const std::vector<Way>& Ways() const { return m_ways; }
    glm::vec2 WayTo(Realm zone) const; // the arch towards that zone (the first one if there's none)
    const Way* WayNear(glm::vec2 pos, float range) const;
    glm::vec2 TravelGate() const { return m_ways.empty() ? glm::vec2(0.0f) : m_ways.front().pos; } // (the first)
    const std::vector<HexCoord>& TravelGap() const { return m_travelGap; } // the wall hexes opened for them
    // The crypt only: where its skeleton bands camp, the boss's hall, its chest, and the crystal beyond.
    const std::vector<glm::vec2>& Camps() const { return m_camps; }
    glm::vec2 BossHall() const { return m_bossHall; }
    glm::vec2 Chest() const { return m_chest; }
    glm::vec2 Crystal() const { return m_crystal; }
    const std::vector<HexCoord>& WalkableHexes() const { return m_walkable; }

    const std::vector<Prop>& Props() const { return m_props; }
    const std::vector<Collider>& Colliders() const { return m_colliders; }
    static const std::vector<std::string>& Assets(); // asset paths (relative to the client's assets/)
    static int AssetIndex(std::string_view file);    // by file name, -1 if unknown

    // Pushes a circle at `pos` out of every collider and back inside the map.
    glm::vec2 Resolve(glm::vec2 pos, float radius) const;

private:
    static std::size_t Index(HexCoord h) { return std::size_t(h.r * kCols + h.c); }
    void Add(std::string_view asset, glm::vec2 pos, float yaw, float scale, float collide, float y = 0.0f);
    void Block(glm::vec2 pos, float radius) { m_colliders.push_back({pos, radius}); }
    void PlaceTile(HexCoord h, std::uint8_t roadMask, std::uint8_t riverMask);

    std::vector<Ground> m_ground;
    std::vector<std::uint8_t> m_roadEdges, m_riverEdges;
    std::vector<Region> m_region;
    std::vector<Prop> m_props;
    std::vector<Collider> m_colliders;
    std::vector<HexCoord> m_walkable;
    std::vector<std::uint8_t> m_walkMask;
    std::vector<glm::vec2> m_walkPoint;
    std::vector<std::vector<std::uint32_t>> m_grid; // collider indices per 8 m cell (fast lookups)
    glm::vec2 m_min{0.0f}, m_max{0.0f};
    int m_gridW = 0, m_gridH = 0;
    HexCoord m_town{};
    glm::vec2 m_inn{0.0f}, m_innDoor{0.0f}, m_smith{0.0f}, m_smithDoor{0.0f}, m_shop{0.0f}, m_shopDoor{0.0f}, m_giver{0.0f};
    std::vector<ResourceNode> m_nodes;
    Realm m_realm = Realm::Valley;
    glm::vec2 m_gate{0.0f}, m_bossHall{0.0f}, m_chest{0.0f}, m_crystal{0.0f};
    std::vector<Way> m_ways;
    std::vector<HexCoord> m_travelGap;
    std::vector<glm::vec2> m_camps;
};

// ------------------------------------------------------------------------------------------
// Battle field: the tactics arena a bubble raises (24 x 24 one-metre tiles with heights).
// Made the same way on every machine from the bubble's centre and id, so only those travel.
// ------------------------------------------------------------------------------------------
struct BattleField {
    static constexpr int kSize = 24;          // tiles across
    static constexpr float kHalf = float(kSize) * 0.5f - 0.5f; // grid index of the middle
    static constexpr float kStep = 0.5f;      // one height step
    static constexpr float kBase = 0.3f;      // the floor's lowest tiles stand this high
    enum Tile : std::uint8_t { None = 0, Floor = 1, Rock = 2, Obstacle = 3 }; // Obstacle: a tree, a wall... (not water)
    // Rocks and obstacles stop arrows and spells.
    bool BlocksShots(int i, int j) const {
        if (i < 0 || j < 0 || i >= kSize || j >= kSize) return false;
        const std::uint8_t t = tile[std::size_t(Index(i, j))];
        return t == Rock || t == Obstacle;
    }

    glm::vec2 centre{0.0f};
    std::array<std::uint8_t, kSize * kSize> tile{};   // Tile
    std::array<std::uint8_t, kSize * kSize> height{}; // steps (0..3)

    static BattleField Make(const Zone& zone, glm::vec2 centre, std::uint32_t seed);

    static int Index(int i, int j) { return j * kSize + i; }
    glm::vec2 TileCentre(int i, int j) const { return centre + glm::vec2(float(i) - kHalf, float(j) - kHalf); }
    bool TileAt(glm::vec2 p, int& i, int& j) const; // false outside the grid
    bool IsFloor(int i, int j) const { return i >= 0 && j >= 0 && i < kSize && j < kSize && tile[std::size_t(Index(i, j))] == Floor; }
    float Top(int i, int j) const { return kBase + float(height[std::size_t(Index(i, j))]) * kStep; }
};

} // namespace realms
