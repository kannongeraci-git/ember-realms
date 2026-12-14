#pragma once
// Ember Realms - the tactics battle rules, shared by the server (which decides everything), the
// client (which previews moves and plays what the server says happened) and the bots.
//
//   Units take turns by speed: every unit's charge (CT) grows by its Speed until one reaches 100.
//   A turn is one Move (up to Move tiles, climbing up to Jump height steps a tile) and one Act
//   (attack, or drink a potion), in either order, then choosing which way to face. Higher ground
//   (+10% a step) and hitting from the side (+15%) or the back (+25%) deal more damage. Blows are
//   physical (Physical Attack against Physical Defense) or, for mages, magical (Magic Attack against
//   Magic Defense). Arrows and spells need a clear line: rocks, trees and walls stop them. A side wins
//   when the other has nobody standing; a hero on the rim of the field may escape instead.
//   Health and potions carry over from one battle to the next: sleep at the inn, or drink potions.
//   Heroes earn experience for skeletons felled, level up, and put a stat point a level where they like.
//
//   The dice (after Dungeons & Dragons): every hero has six ability scores - Strength, Dexterity,
//   Constitution, Intelligence, Wisdom, Charisma - bought with 27 points when the hero is made and
//   raised by two at levels 4, 8, 12, 16 and 19. Each score's modifier, (score - 10) / 2, feeds the
//   stats above. An attack rolls a d20 + the attacker's to-hit bonus (proficiency by level + its key
//   ability) against the target's Armor Class; +2 from the side, +1 a step of higher ground, and from
//   behind it rolls twice and keeps the better (advantage). A natural 20 always hits, for double damage;
//   a natural 1 always misses.
//   Opportunity attacks: stepping out of the tile right in front of an enemy (the way it faces) lets
//   that enemy strike at you, once until its next turn. Heroes and skeletons alike.
//   Falling in battle costs a hero some experience (never a level).

#include "Shared.h"

#include <optional>

namespace realms {

constexpr float kTurnSeconds = 30.0f;        // a player's turn passes after this
constexpr float kMoveSecondsPerTile = 0.22f; // how long the walk takes on screen
constexpr float kAttackSeconds = 1.3f, kPotionSeconds = 1.2f;
constexpr int kPotionHeal = 60; // (how many a hero carries: kPotionsStart, kPotionsMax in Shared.h)

struct UnitStats {
    int hp;
    int physAttack, magicAttack, physDefense, magicDefense;
    int speed, move, jump;
    int range;  // in tiles (1 = melee)
    bool magic; // its blows are magical: Magic Attack against the target's Magic Defense
    int ac = 10;    // Armor Class: what an attack roll must reach to hit
    int toHit = 0;  // added to the d20
    int Attack() const { return magic ? magicAttack : physAttack; }
    int DefenseAgainst(const UnitStats& attacker) const { return attacker.magic ? magicDefense : physDefense; }
};
UnitStats HeroStats(CharacterClass c);
UnitStats MonsterStats(MonsterKind k);

// ------------------------------------------------------------------------------------------
// Ability scores (D&D): bought with 27 points at creation (8 to 15 each), +2 to share out at levels
// 4, 8, 12, 16 and 19 (20 at most).
// ------------------------------------------------------------------------------------------
enum class Ability : std::uint8_t { Str = 0, Dex = 1, Con = 2, Int = 3, Wis = 4, Cha = 5, Count = 6 };
const char* AbilityName(Ability a);   // "Strength"
const char* AbilityShort(Ability a);  // "STR"
const char* AbilityEffect(Ability a); // what it does here
inline int Mod(int score) { return score >= 10 ? (score - 10) / 2 : -((11 - score) / 2); }
constexpr int kPointBuy = 27, kAbilityMin = 8, kAbilityBuyMax = 15, kAbilityMax = 20, kAsiPoints = 2;
int PointBuyCost(int score); // 8 costs 0 ... 15 costs 9
int PointBuySpent(const std::uint8_t (&scores)[6]);
bool ValidPointBuy(const std::uint8_t (&scores)[6]);
void ClassAbilities(CharacterClass c, std::uint8_t (&out)[6]); // the class's suggested spread (27 points)
Ability KeyAbility(CharacterClass c);                            // what its attacks roll with
inline int Proficiency(int level) { return 2 + (std::max(1, level) - 1) / 4; }
inline bool IsAsiLevel(int level) { return level == 4 || level == 8 || level == 12 || level == 16 || level == 19; }
int ArmorBase(CharacterClass c); // its armour's AC before Dexterity (the Barbarian's own toughness instead)
// CHA haggles: 5% off prices and 5% more for what you sell, a point of modifier.
int BuyPrice(int gold, int chaMod);
int SellPrice(int value, int chaMod);

// Growth: experience, levels, and one stat point a level.
enum class Stat : std::uint8_t { Vitality = 0, Strength = 1, Intellect = 2, Guard = 3, Spirit = 4, Speed = 5, Count = 6 };
const char* StatName(Stat s);
const char* StatEffect(Stat s); // "+12 HP" ...
constexpr int kMaxLevel = 20;
constexpr int kHpPerLevel = 5; // every level, by itself
struct Progress {
    std::uint8_t level = 1;
    std::uint32_t xp = 0; // towards the next level
    std::uint8_t points = 0;
    std::uint8_t spent[6] = {}; // by Stat
    std::uint8_t ability[6] = {}; // by Ability (all 0: not set yet - the class's own spread)
    std::uint8_t asi = 0;         // ability points to share out (from levels 4, 8, ...)
    bool HasAbilities() const { return ability[0] != 0; }
    int AbilityMod(Ability a) const { return Mod(ability[int(a)]); }
};
void EnsureAbilities(Progress& p, CharacterClass c); // gives the class's spread if none was set
constexpr float kDeathXpLoss = 0.15f; // of what the level needs: lost when a hero falls in battle
int DeathXpLoss(const Progress& p);    // (never more than the experience gathered towards the next level)
inline std::uint32_t XpForNext(int level) { return std::uint32_t(50 * level); }
int MonsterXp(MonsterKind k);
int GainXp(Progress& p, int xp); // returns the levels gained
UnitStats HeroStats(CharacterClass c, const Progress& p);
// What the ability scores add to the class's stats (hp, attacks, magic defense, speed, AC, to-hit).
UnitStats AbilityBonus(CharacterClass c, const Progress& p);
// ------------------------------------------------------------------------------------------
// Loot: gold and gear. Every skeleton felled may drop gold (often) and an item (now and then);
// gear is worn in eleven slots and adds to a hero's stats. (Head gear shows on the hero: see Characters.cpp.)
// ------------------------------------------------------------------------------------------
// Where gear is worn. (The first four numbers stay as they were: saved characters keep them.) An item's
// slot says where it goes; a ring (RingRight) goes on whichever hand is free.
enum class ItemSlot : std::uint8_t {
    MainHand = 0, Chest = 1, Amulet = 2, Head = 3, OffHand = 4, Arms = 5, Legs = 6, Feet = 7, RingRight = 8, RingLeft = 9, Belt = 10, Count = 11,
    Weapon = MainHand, Armor = Chest, Charm = Amulet, Ring = RingRight, // (the older names)
};
enum class Rarity : std::uint8_t { Common = 0, Uncommon = 1, Rare = 2 }; // Rare: only made at the smith
const char* SlotName(ItemSlot s);
// What a new hero starts with in hand (item ids; 0 = nothing): their class's weapon, and the Knight's buckler.
std::uint8_t StartMainHand(CharacterClass cls);
std::uint8_t StartOffHand(CharacterClass cls);
constexpr std::uint8_t kStartFeet = 33; // Worn Boots: every new hero starts in them
struct ItemDef {
    const char* name;
    ItemSlot slot;
    Rarity rarity;
    int physAttack, magicAttack, physDefense, magicDefense, hp, speed;
    int value; // gold when sold
};
int ItemCount();                      // item ids run from 1 to ItemCount(); 0 means "nothing"
const ItemDef* Item(std::uint8_t id); // nullptr for 0 or an unknown id
std::string ItemBonuses(const ItemDef& item); // "+3 Attack, +1 Speed"
const char* ItemLore(std::uint8_t id);         // a line of story for the item (nullptr if it has none)
bool TwoHanded(std::uint8_t id);               // takes both hands: nothing in the Off Hand with it (the bows)

constexpr float kGoldDropChance = 0.75f;     // per skeleton
constexpr float kCommonDropChance = 0.18f;   // per skeleton
constexpr float kUncommonDropChance = 0.04f; // per skeleton
constexpr int kBagMax = 24;
enum class ItemAction : std::uint8_t { Equip = 0, Unequip = 1, Sell = 2 };

// The shop on each town's square: what it sells, and for how much. Its shelves change every kShopRestockSeconds.
// The valley's (Hearthmoor Goods) keeps every common piece and two uncommon ones; the Darkwood's (the Mossbark
// Trading Post) six uncommon pieces and a few commons. Rare gear is never sold: the smith makes it.
constexpr std::uint32_t kShopRestockSeconds = 3600;
std::vector<std::uint8_t> ShopStock(Realm zone, std::uint32_t restock); // restock: which shelf-filling (seconds / kShopRestockSeconds)
int ShopPrice(std::uint8_t id);                                         // before haggling (BuyPrice); 0: not for sale
const char* ShopName(Realm zone);
bool DesertItem(std::uint8_t id); // the Sunscar's own gear: dropped (and sold) only there

// Quests: each town has someone with work for heroes - the mayor of Hearthmoor, the warden of Ashgrove. Take a
// quest from them (it must be your level), do it anywhere in their zone, and come back to them for the reward.
// Each quest is done once a hero. Up to kQuestsActive at a time.
enum class QuestKind : std::uint8_t { Slay = 0, Gather = 1, Boss = 2 };
constexpr std::uint8_t kAnyRegion = 255;
struct QuestDef {
    const char* name;
    Realm zone;            // whose town gives it (and where it's done; Slay anywhere also counts the dungeon below)
    QuestKind kind;
    std::uint8_t target;   // Slay: a Region (kAnyRegion: anywhere in the zone); Gather: a Mat; Boss: unused
    std::uint16_t count;   // skeletons felled, or resources gathered (Boss: 1)
    std::uint8_t minLevel;
    std::uint16_t gold, xp;
    std::uint8_t item;     // a piece of gear as well (0: none)
    std::uint8_t potions;
    const char* ask;       // what the giver says
};
constexpr int kQuestsActive = 5;
constexpr float kGiverRange = 3.2f; // how near the quest-giver you must stand to talk
int QuestCount();
const QuestDef& Quest(int id);  // ids 0 .. QuestCount() - 1
const char* QuestGiver(Realm zone); // "Mayor Odrin", "Warden Hesk"
std::string QuestGoal(const QuestDef& q); // "Fell 8 skeletons in Thornwood"
enum class QuestState : std::uint8_t { Open = 0, Active = 1, Ready = 2, Done = 3 }; // Ready: done, not yet handed in
enum class QuestOp : std::uint8_t { Accept = 0, Claim = 1, Abandon = 2 };

// Tools make gathering better: twice as much from the nodes they suit. Iron can't be mined without a pickaxe.
enum class Tool : std::uint8_t { Axe = 0, Pickaxe = 1, Sickle = 2, Count = 3 };
const char* ToolName(Tool t);
Tool NodeTool(NodeKind k);

struct Gear {
    std::uint32_t gold = 0;
    std::uint8_t equipped[int(ItemSlot::Count)] = {}; // by ItemSlot
    std::vector<std::uint8_t> bag;
    std::uint16_t mats[int(Mat::Count)] = {}; // resources gathered and dropped by skeletons
    std::uint8_t tools = 0;                   // bit per Tool
    bool Has(Tool t) const { return (tools >> int(t)) & 1; }
};
int GatherYield(const Gear& gear, NodeKind k); // 0: can't (iron without a pickaxe)

// Crafting: the smith makes tools, weapons, armour and charms from resources; the innkeeper brews potions.
enum class CraftKind : std::uint8_t { Tool = 0, Item = 1, Potion = 2 };
struct Recipe {
    CraftKind kind;
    std::uint8_t result; // Tool, or item id
    Place where;
    std::uint8_t cost[int(Mat::Count)];
    std::uint16_t gold;
};
int RecipeCount();
const Recipe& GetRecipe(int index);
std::string RecipeName(const Recipe& r);
// nullptr when it can be made; otherwise why not ("Not enough Iron", "Your bag is full"...)
const char* CraftBlocked(const Gear& gear, int potions, const Recipe& r, int chaMod = 0);
void PayFor(Gear& gear, const Recipe& r, int chaMod = 0);

// Elites: a skeleton champion leading its band - much tougher, worth three times the experience, and it
// drops more gold, bones, and often an Ember Core (for the smith's best work).
constexpr float kEliteGroupChance = 0.3f;
UnitStats EliteStats(UnitStats s);
UnitStats BossStats(UnitStats s); // the Bone King, at the end of the crypt
UnitStats WorldBossStats(UnitStats s, int pool); // a giant: hits hard, and `pool` health
inline int RankXp(int rank) { return rank == 3 ? 20 : rank == 2 ? 8 : rank == 1 ? 3 : 1; } // times a skeleton's experience
constexpr float kBoneDropChance = 0.5f, kEliteEmberChance = 0.6f, kEliteUncommonChance = 0.25f;
UnitStats GearBonus(const Gear& gear); // (only hp, the attacks, the defenses and speed are set)
UnitStats HeroStats(CharacterClass c, const Progress& p, const Gear& gear);

// Skeleton camps further from town are higher level: tougher, and worth more experience.
constexpr int kMaxMonsterLevel = 15; // (the valley tops out at 5; the Darkwood runs 5 to 10; the Sunscar 10 to 15)
UnitStats MonsterStats(MonsterKind k, int level);
int MonsterXp(MonsterKind k, int level);

enum Side : std::uint8_t { kHeroes = 0, kMonsters = 1 };
// Facing: 0 = +x, 1 = +z, 2 = -x, 3 = -z
float FacingYaw(int facing);          // the yaw (Ember convention) for a facing
int FacingToward(int di, int dj);     // the facing that looks along (di, dj)

struct BattleUnit {
    std::uint8_t side = kHeroes;
    std::uint16_t id = 0;   // player id or monster id
    std::uint8_t kind = 0;  // CharacterClass or MonsterKind
    std::uint8_t level = 1;
    std::uint8_t rank = 0;  // 1 = elite, 2 = the crypt's boss, 3 = a world boss
    UnitStats stats{};      // as it fights (a hero's include its level and stat points)
    std::int8_t i = 0, j = 0;
    std::uint8_t facing = 0;
    std::int16_t hp = 1, maxHp = 1;
    std::int16_t ct = 0;
    std::uint8_t potions = 0;
    bool alive = true;
    bool reaction = true; // its opportunity attack, until its next turn (not on the wire: each side keeps it)
    std::array<std::uint8_t, 3> cool{}; // turns until each class ability can be used again (heroes; BattleTurn carries the acting unit's)

    const UnitStats& Stats() const { return stats; }
    int Tile() const { return BattleField::Index(i, j); }
    static BattleUnit Make(std::uint8_t side, std::uint16_t id, std::uint8_t kind);
};

enum HitFlags : std::uint8_t { kHitSide = 1, kHitBack = 2, kHitHigh = 4, kHitLow = 8, kHitKill = 16, kHitMiss = 32, kHitCrit = 64, kHitOpportunity = 128 };
enum class BattleAction : std::uint8_t { Move = 0, Attack = 1, Potion = 2, EndTurn = 3, Escape = 4, Skill = 5 }; // Skill: i = slot, target

// ------------------------------------------------------------------------------------------
// Class abilities: three a class, unlocked at levels 2, 4 and 7. Using one is the turn's action; then it rests
// for a few turns (its cooldown).
// ------------------------------------------------------------------------------------------
enum class SkillAim : std::uint8_t { Enemy, Self, Ally };   // Ally: yourself or a hero near you
enum class SkillEffect : std::uint8_t {
    Strike,   // a blow (or shot, or spell), harder than usual
    Stun,     // a blow that knocks the target back in the turn order
    Slow,     // a blow that slows the target (it acts later)
    Splash,   // the target, and every enemy beside it (at `splash` of the power)
    Around,   // every enemy within `reach` tiles of you
    Backstab, // a blow that does double from the side or behind
    Heal,     // `power` of the target's most health back
    Dash,     // you may move again this turn
};
constexpr int kSkillSlots = 3;
struct SkillDef {
    const char* name;
    std::uint8_t level;    // unlocked at
    std::uint8_t cooldown; // turns it rests after use
    SkillAim aim;
    SkillEffect effect;
    float power;           // damage times this (a heal: this share of most health)
    int reach;             // Enemy: tiles added to the weapon's range; Around: radius; Ally: tiles away
    bool advantage;        // rolls twice, keeps the better
    float splash;          // Splash: the others take this share
    const char* text;
};
const SkillDef& ClassSkill(CharacterClass c, int slot);
bool SkillUnlocked(const BattleUnit& u, int slot); // by level
constexpr int kAutoFacing = 255; // EndTurn: let the server turn us to the nearest enemy

namespace rules {
constexpr int kTiles = BattleField::kSize * BattleField::kSize;

struct Reach {
    std::array<std::int16_t, kTiles> steps; // -1 = can't get there
    std::array<std::int16_t, kTiles> prev;
};
// Where units[self] can walk in `maxSteps` (its Move by default). Other standing units block.
Reach Reachable(const BattleField& field, const std::vector<BattleUnit>& units, int self, int maxSteps = -1);
// The tiles walked to reach `tile`, in order (the start is left out). Empty if unreachable.
std::vector<int> PathTo(const Reach& reach, int tile);

int Find(const std::vector<BattleUnit>& units, std::uint8_t side, std::uint16_t id); // -1 if absent
int UnitAt(const std::vector<BattleUnit>& units, int tile);                         // standing units only

// On the rim of the field (the edge of the bubble): a hero standing here may escape.
bool IsRim(const BattleField& field, int i, int j);

// Is the straight line between two tiles clear of rocks, trees and walls? (Arrows and spells need it.)
bool ClearShot(const BattleField& field, int fromI, int fromJ, int toI, int toJ);
// In reach by distance alone (so the screen can say "no clear shot" when only the line is blocked).
bool InReach(const BattleField& field, const BattleUnit& attacker, int fromI, int fromJ, const BattleUnit& target);

// Could `attacker`, standing on (fromI, fromJ), attack `target`?
bool CanAttack(const BattleField& field, const BattleUnit& attacker, int fromI, int fromJ, const BattleUnit& target);
struct Hit {
    int damage = 0;
    std::uint8_t flags = 0;
    int natural = 0, total = 0; // the d20, and the d20 with its bonus (Strike only)
};
// What a blow does if it lands (no dice): the damage and where it comes from.
Hit Damage(const BattleField& field, const BattleUnit& attacker, int fromI, int fromJ, const BattleUnit& target);
// The attack roll: the bonus on the d20, whether it rolls twice (from behind), and what it must reach.
struct Odds {
    int bonus = 0, ac = 10;
    bool advantage = false;
};
Odds AttackOdds(const BattleField& field, const BattleUnit& attacker, int fromI, int fromJ, const BattleUnit& target);
float HitChance(const Odds& odds);   // 0..1 (a 20 always hits, a 1 always misses)
float ExpectedDamage(const BattleField& field, const BattleUnit& attacker, int fromI, int fromJ, const BattleUnit& target);
// A blow with the dice: `d20a` and `d20b` are two rolls of 1..20 (the second counts only with advantage).
Hit Strike(const BattleField& field, const BattleUnit& attacker, int fromI, int fromJ, const BattleUnit& target, int d20a, int d20b, bool opportunity = false);
constexpr float kHitDamageScale = 1.35f; // blows that land hit harder than before the dice (misses make up for it)

// Opportunity attacks. A unit threatens the one tile right in front of it (within a blade's reach of height).
bool Threatens(const BattleField& field, const BattleUnit& unit, int i, int j);
struct Provoke {
    int step; // the walk reaches path[step] by leaving the tile before it (its start, for step 0)...
    int unit; // ...and this enemy (an index) strikes as it goes
};
// Who strikes at units[self] as it walks `path` (each enemy once, and only those with their reaction left).
// An escape over the rim is a walk to -1.
std::vector<Provoke> PathProvokes(const BattleField& field, const std::vector<BattleUnit>& units, int self, const std::vector<int>& path);

// Turn order. NextUnit charges everyone until somebody reaches 100 and returns who.
int NextUnit(std::vector<BattleUnit>& units);
void EndTurn(BattleUnit& unit, bool moved, bool acted);
std::vector<int> Preview(const std::vector<BattleUnit>& units, int current, int count); // who acts next
int FaceNearestEnemy(const std::vector<BattleUnit>& units, int self);                   // a facing

// A simple fighter: what the skeletons do, and what bots and the autopilot do for heroes.
struct Plan {
    bool potion = false;
    int moveTile = -1; // walk here first...
    int target = -1;   // ...then attack this unit (an index)
};
Plan Choose(const BattleField& field, const std::vector<BattleUnit>& units, int self, bool canMove, bool canAct);
} // namespace rules
namespace rules {
// Can units[self] use its ability `slot` on units[target] now (cooldown and level aside)? Self abilities: target = self.
bool SkillValid(const BattleField& field, const std::vector<BattleUnit>& units, int self, int slot, int target);
// The ability's blow (no dice): what it would do, for the screen.
Hit SkillDamage(const BattleField& field, const BattleUnit& attacker, const BattleUnit& target, const SkillDef& skill);
// The ability's blow, with the dice.
Hit SkillStrike(const BattleField& field, const BattleUnit& attacker, const BattleUnit& target, const SkillDef& skill, int d20a, int d20b);
// Who else an Around or Splash ability hits (indices), besides the main target.
std::vector<int> SkillAlsoHits(const std::vector<BattleUnit>& units, int self, int target, const SkillDef& skill);
} // namespace rules

// ------------------------------------------------------------------------------------------
// What the server tells the fighters (reliable messages), parsed into one struct.
// ------------------------------------------------------------------------------------------
struct UnitKey {
    std::uint8_t side = 0;
    std::uint16_t id = 0;
    bool operator==(const UnitKey&) const = default;
};

struct BattleEvent {
    Msg type{};
    std::uint16_t battle = 0;
    UnitKey unit, target;              // who moved / attacked / healed / whose turn; who was hit
    std::vector<BattleUnit> units;     // BattleState
    std::vector<std::uint8_t> path;    // BattleMoved: i, j pairs
    std::vector<UnitKey> order;        // BattleTurn: who acts next
    float seconds = 0.0f;              // BattleTurn: time left
    bool moved = false, acted = false; // BattleTurn
    int amount = 0, hp = 0;            // BattleHit / BattleHeal
    std::uint8_t flags = 0, facing = 0, potions = 0;
    std::uint8_t natural = 0, total = 0; // BattleHit: the attack roll
    std::array<std::uint8_t, 3> cool{};  // BattleTurn: the acting unit's ability cooldowns
    int slot = 0;                        // BattleSkill
};
bool ParseBattleEvent(Msg type, Reader& r, BattleEvent& out); // false: not a battle event, or malformed

namespace wire { // the messages themselves
Writer State(std::uint16_t battle, const std::vector<BattleUnit>& units);
Writer Turn(std::uint16_t battle, UnitKey unit, float seconds, bool moved, bool acted, const std::vector<UnitKey>& order,
           const std::array<std::uint8_t, 3>& cool = {});
Writer Skill(std::uint16_t battle, UnitKey unit, int slot);
Writer Moved(std::uint16_t battle, UnitKey unit, std::uint8_t facing, const std::vector<int>& tiles);
Writer Hit(std::uint16_t battle, UnitKey attacker, UnitKey target, int damage, int hpLeft, std::uint8_t flags, std::uint8_t facing, int natural = 0, int total = 0);
Writer Heal(std::uint16_t battle, UnitKey unit, int amount, int hp, std::uint8_t potions);
Writer Face(std::uint16_t battle, UnitKey unit, std::uint8_t facing);
Writer Act(BattleAction action, int i = 0, int j = 0, UnitKey target = {}); // client -> server
} // namespace wire

// A fighter's copy of the battle it is in, kept up to date from the events.
struct BattleMirror {
    std::uint16_t id = 0;
    BattleField field;
    std::vector<BattleUnit> units;
    UnitKey turn;
    bool hasTurn = false, moved = false, acted = false;
    float turnLeft = 0.0f;
    std::vector<UnitKey> order;

    void Apply(const BattleEvent& e);
    int Self(std::uint16_t playerId) const { return rules::Find(units, kHeroes, playerId); }
    bool MyTurn(std::uint16_t playerId) const { return hasTurn && turn.side == kHeroes && turn.id == playerId; }
};

// Plays a hero by itself (the bots; the client's autopilot). Call every tick; send what it returns.
struct AutoBattler {
    float wait = 0.0f;
    UnitKey lastTurn;
    std::optional<Writer> Think(const BattleMirror& battle, std::uint16_t playerId, float dt);
};

} // namespace realms
