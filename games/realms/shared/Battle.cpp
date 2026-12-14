#include "Battle.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace realms {

namespace {
UnitStats ClassBase(CharacterClass c) {
    switch (c) { //                           hp  pAtk mAtk pDef mDef spd move jump range magic
        case CharacterClass::Knight: return {170, 34, 8, 16, 10, 8, 4, 2, 1, false};    // takes hits
        case CharacterClass::Barbarian: return {150, 42, 6, 10, 6, 9, 4, 2, 1, false};  // hits hardest; spells hurt
        case CharacterClass::Mage: return {110, 10, 36, 6, 14, 9, 3, 1, 4, true};       // spells, four tiles away
        case CharacterClass::Archer: return {115, 30, 10, 7, 8, 10, 4, 2, 6, false};    // shoots six tiles; frail up close
        default: return {125, 30, 10, 8, 8, 12, 5, 3, 1, false};                        // Rogue: fast, gets behind
    }
}
} // namespace

// The class at level 1 with its own ability spread (what the character creator shows by default).
UnitStats HeroStats(CharacterClass c) { return HeroStats(c, Progress{}); }

const char* AbilityName(Ability a) {
    static const char* names[] = {"Strength", "Dexterity", "Constitution", "Intelligence", "Wisdom", "Charisma"};
    return names[std::min<int>(int(a), 5)];
}
const char* AbilityShort(Ability a) {
    static const char* names[] = {"STR", "DEX", "CON", "INT", "WIS", "CHA"};
    return names[std::min<int>(int(a), 5)];
}
const char* AbilityEffect(Ability a) {
    static const char* effects[] = {
        "Knights and Barbarians: to-hit and Physical Attack (+2 a point of modifier)",
        "Armor Class, Speed; Rogues and Archers: to-hit and Physical Attack",
        "Health (+6, and +2 a level, a point of modifier); a Barbarian's Armor Class",
        "Mages: to-hit and Magic Attack (+2 a point of modifier)",
        "Magic Defense (+2 a point of modifier)",
        "Prices: 5% off at the inn and the smith, and 5% more when you sell, a point of modifier",
    };
    return effects[std::min<int>(int(a), 5)];
}
int PointBuyCost(int score) {
    static const int cost[] = {0, 1, 2, 3, 4, 5, 7, 9}; // 8..15
    return cost[std::clamp(score, kAbilityMin, kAbilityBuyMax) - kAbilityMin];
}
int PointBuySpent(const std::uint8_t (&scores)[6]) {
    int spent = 0;
    for (std::uint8_t s : scores) spent += PointBuyCost(s);
    return spent;
}
bool ValidPointBuy(const std::uint8_t (&scores)[6]) {
    for (std::uint8_t s : scores)
        if (s < kAbilityMin || s > kAbilityBuyMax) return false;
    return PointBuySpent(scores) <= kPointBuy;
}
void ClassAbilities(CharacterClass c, std::uint8_t (&out)[6]) {
    static const std::uint8_t spread[][6] = {
        // STR DEX CON INT WIS CHA  (all 27 points)
        {15, 10, 14, 8, 13, 12}, // Knight
        {15, 13, 14, 8, 12, 10}, // Barbarian
        {8, 14, 13, 15, 12, 10}, // Mage
        {8, 15, 13, 12, 10, 14}, // Rogue
        {10, 15, 13, 8, 14, 12}, // Archer
    };
    std::copy(std::begin(spread[int(c) % 5]), std::end(spread[int(c) % 5]), std::begin(out));
}
Ability KeyAbility(CharacterClass c) {
    switch (c) {
        case CharacterClass::Mage: return Ability::Int;
        case CharacterClass::Rogue:
        case CharacterClass::Archer: return Ability::Dex;
        default: return Ability::Str;
    }
}
int ArmorBase(CharacterClass c) {
    switch (c) {
        case CharacterClass::Knight: return 17;  // mail and a shield (no Dexterity)
        case CharacterClass::Barbarian: return 10; // + Dexterity + Constitution
        case CharacterClass::Archer: return 12;  // studded leather
        default: return 11;                       // leather, robes
    }
}
namespace {
const QuestDef kQuests[] = { // (new quests go at the end: heroes keep their quests by number)
    // the valley: Mayor Odrin of Hearthmoor
    {"Bones in the Meadow", Realm::Valley, QuestKind::Slay, kAnyRegion, 6, 1, 40, 80, 0, 1,
     "Skeletons have been walking out of the hills. Put six of them back in the ground, would you?"},
    {"Timber for the Mill", Realm::Valley, QuestKind::Gather, std::uint8_t(Mat::Wood), 6, 1, 30, 60, 31, 0,
     "Our mill wants wood and my woodcutters won't go past the fields. Six logs, and the bracers are yours."},
    {"Herbs for the Fox", Realm::Valley, QuestKind::Gather, std::uint8_t(Mat::Herb), 5, 2, 30, 80, 0, 3,
     "The innkeeper's out of herbs. Five of them, and she'll pay you in potions."},
    {"The Thornwood Camp", Realm::Valley, QuestKind::Slay, std::uint8_t(Region::Forest), 8, 2, 70, 150, 8, 0,
     "There's a camp of them in the Thornwood, by the old road west. Fell eight and bring me back a tooth."},
    {"Stone for the Wall", Realm::Valley, QuestKind::Gather, std::uint8_t(Mat::Stone), 8, 3, 60, 150, 30, 0,
     "If the dead keep coming we'll want a wall. Eight stones from the hills, for a start."},
    {"The Old Keep", Realm::Valley, QuestKind::Slay, std::uint8_t(Region::Ruins), 10, 3, 110, 260, 40, 0,
     "The Old Keep north of town is where they come from, I'm sure of it. Ten of them, at the keep itself."},
    {"The Bone King", Realm::Valley, QuestKind::Boss, 0, 1, 4, 160, 400, 39, 2,
     "Under the keep there's a crypt, and in it a king of bones. End him, and Hearthmoor will sleep again."},
    // the Darkwood: Warden Hesk of Ashgrove
    {"Into the Murk", Realm::Darkwood, QuestKind::Slay, kAnyRegion, 10, 5, 120, 450, 0, 2,
     "So you came down the Pale Road. Good. The forest is crawling: fell ten of them, anywhere, and we'll talk."},
    {"Iron for Ashgrove", Realm::Darkwood, QuestKind::Gather, std::uint8_t(Mat::Iron), 6, 5, 100, 400, 37, 0,
     "Our smith has nothing to work. Six iron from the barrow hills - you'll want a pickaxe."},
    {"The Hanged Oak", Realm::Darkwood, QuestKind::Slay, std::uint8_t(Region::Farms), 8, 6, 150, 600, 38, 0,
     "Something gathers at the Hanged Oak, west of here. Eight of them, and don't look up at the branches."},
    {"Gloomwater", Realm::Darkwood, QuestKind::Slay, std::uint8_t(Region::Lake), 8, 6, 150, 600, 41, 0,
     "The bog to the east swallows anyone who goes alone. Go with friends; come back with eight fewer of them."},
    {"The Witch's Hollow", Realm::Darkwood, QuestKind::Slay, std::uint8_t(Region::Ruins), 10, 7, 220, 900, 36, 2,
     "Far north is the Hollow, where she raises them. Ten of hers. Then we'll know if you're ready."},
    {"The Hollow Witch", Realm::Darkwood, QuestKind::Boss, 0, 1, 8, 350, 1500, 15, 3,
     "Under the Hollow, in the Rootdeep, she sits among the roots. Kill her, and this forest might see the sun."},
    // the Sunscar: Caravan-master Idris of Palmwell
    {"Sand in the Wind", Realm::Sunscar, QuestKind::Slay, kAnyRegion, 12, 10, 220, 800, 0, 3,
     "You came through the Darkwood and you still have both arms. Out on the flats, fell twelve of whatever moves."},
    {"Palm Wood", Realm::Sunscar, QuestKind::Gather, std::uint8_t(Mat::Wood), 10, 10, 180, 700, 0, 2,
     "The caravans need new axles and there's no wood but palm. Ten logs from round the oases."},
    {"The Bone Fields", Realm::Sunscar, QuestKind::Slay, std::uint8_t(Region::Farms), 10, 11, 260, 1000, 57, 0,
     "North is where the last caravan died. Its dead got up again. Ten of them - and mind the scorpions' nests."},
    {"Mirage Pool", Realm::Sunscar, QuestKind::Slay, std::uint8_t(Region::Lake), 10, 11, 260, 1000, 0, 3,
     "There's water in the middle of the Sunscar, and everything that lives out there knows it. Clear it: ten of them."},
    {"The Dune Sea", Realm::Sunscar, QuestKind::Slay, std::uint8_t(Region::Forest), 10, 12, 300, 1100, 58, 0,
     "South-east the dunes go on forever, and the scorpions under them are as big as a cart. Ten, and the mail is yours."},
    {"Iron of the Red Cliffs", Realm::Sunscar, QuestKind::Gather, std::uint8_t(Mat::Iron), 8, 12, 240, 900, 0, 3,
     "Our smith says the red cliffs are full of iron. Eight, and bring a pickaxe."},
    {"The Valley of Kings", Realm::Sunscar, QuestKind::Slay, std::uint8_t(Region::Ruins), 12, 13, 380, 1400, 60, 2,
     "Far east the old kings sleep under their pyramid - or they did. Their guard walks again. Twelve of them."},
    {"The Sun King", Realm::Sunscar, QuestKind::Boss, 0, 1, 14, 600, 2200, 59, 4,
     "Under the pyramid, in the Buried Tomb, the Sun King wakes. Put him back in his bier, and the sands are yours."},
};
} // namespace

int QuestCount() { return int(std::size(kQuests)); }
const QuestDef& Quest(int id) { return kQuests[std::clamp(id, 0, QuestCount() - 1)]; }
const char* QuestGiver(Realm zone) { return zone == Realm::Darkwood ? "Warden Hesk" : zone == Realm::Sunscar ? "Caravan-master Idris" : "Mayor Odrin"; }

std::string QuestGoal(const QuestDef& q) {
    switch (q.kind) {
        case QuestKind::Gather: return std::string("Gather ") + std::to_string(q.count) + " " + MatName(Mat(q.target));
        case QuestKind::Boss: return std::string("Fell ") + BossName(Below(q.zone)) + " in " + RealmName(Below(q.zone));
        default:
            return std::string("Fell ") + std::to_string(q.count) + " foes " +
                   (q.target == kAnyRegion ? std::string("in ") + RealmName(q.zone) : std::string("at ") + RegionName(Region(q.target), q.zone));
    }
}

namespace {
using SA = SkillAim;
using SE = SkillEffect;
const SkillDef kSkills[int(CharacterClass::Count)][kSkillSlots] = {
    { // Knight
        {"Shield Bash", 2, 3, SA::Enemy, SE::Stun, 0.7f, 0, false, 0.0f, "A blow with the shield: it staggers the enemy, who acts much later."},
        {"Rally", 4, 4, SA::Self, SE::Heal, 0.3f, 0, false, 0.0f, "Catch your breath behind the shield: 30% of your health back."},
        {"Cleave", 7, 3, SA::Self, SE::Around, 0.9f, 1, false, 0.0f, "One wide swing at every enemy beside you."},
    },
    { // Barbarian
        {"Heavy Blow", 2, 2, SA::Enemy, SE::Strike, 1.6f, 0, false, 0.0f, "Everything behind one blow: 160% damage."},
        {"Whirlwind", 4, 3, SA::Self, SE::Around, 1.0f, 1, false, 0.0f, "Spin with the axe out: a full blow to every enemy beside you."},
        {"Second Wind", 7, 5, SA::Self, SE::Heal, 0.4f, 0, false, 0.0f, "Shake off the wounds: 40% of your health back."},
    },
    { // Mage
        {"Fireball", 2, 2, SA::Enemy, SE::Splash, 1.2f, 0, false, 0.5f, "120% to the target, and half that to every enemy beside it."},
        {"Frost Bolt", 4, 2, SA::Enemy, SE::Slow, 1.0f, 0, false, 0.0f, "A full blow that chills: the target acts later."},
        {"Mend", 7, 3, SA::Ally, SE::Heal, 0.35f, 4, false, 0.0f, "35% of their health back, to you or a hero up to 4 tiles away."},
    },
    { // Rogue
        {"Backstab", 2, 2, SA::Enemy, SE::Backstab, 1.0f, 0, true, 0.0f, "Roll twice; from the side or behind it does double."},
        {"Shadow Step", 4, 3, SA::Self, SE::Dash, 0.0f, 0, false, 0.0f, "Slip away: move again this turn (instead of acting)."},
        {"Fan of Knives", 7, 4, SA::Self, SE::Around, 0.7f, 2, false, 0.0f, "Knives at every enemy within 2 tiles: 70% each."},
    },
    { // Archer
        {"Aimed Shot", 2, 2, SA::Enemy, SE::Strike, 1.3f, 2, true, 0.0f, "Two tiles further, rolled twice: 130% damage."},
        {"Pinning Shot", 4, 3, SA::Enemy, SE::Slow, 0.8f, 0, false, 0.0f, "An arrow through the foot: 80% damage, and it acts later."},
        {"Volley", 7, 4, SA::Enemy, SE::Splash, 0.9f, 0, false, 1.0f, "Arrows rain on the target and every enemy beside it: 90% each."},
    },
};
} // namespace

const SkillDef& ClassSkill(CharacterClass c, int slot) {
    return kSkills[std::clamp(int(c), 0, int(CharacterClass::Count) - 1)][std::clamp(slot, 0, kSkillSlots - 1)];
}
bool SkillUnlocked(const BattleUnit& u, int slot) { return u.side == kHeroes && u.level >= ClassSkill(CharacterClass(u.kind), slot).level; }

int ShopPrice(std::uint8_t id) {
    const ItemDef* item = Item(id);
    if (!item || item->rarity == Rarity::Rare) return 0;
    return item->value * (item->rarity == Rarity::Uncommon ? 4 : 3);
}

const char* ShopName(Realm zone) { return zone == Realm::Darkwood ? "Mossbark Trading Post" : zone == Realm::Sunscar ? "The Palmwell Bazaar" : "Hearthmoor Goods"; }
bool DesertItem(std::uint8_t id) { return id >= 57 && id <= 60; }

std::vector<std::uint8_t> ShopStock(Realm zone, std::uint32_t restock) {
    std::vector<std::uint8_t> common, uncommon;
    for (int id = 1; id <= ItemCount(); ++id)
        if (const ItemDef* item = Item(std::uint8_t(id)))
            (item->rarity == Rarity::Common ? common : item->rarity == Rarity::Uncommon ? uncommon : uncommon).push_back(std::uint8_t(id));
    std::erase_if(uncommon, [](std::uint8_t id) { return Item(id)->rarity != Rarity::Uncommon; });
    std::vector<std::uint8_t> desert;
    for (std::uint8_t id : uncommon)
        if (DesertItem(id)) desert.push_back(id);
    std::erase_if(uncommon, [](std::uint8_t id) { return DesertItem(id); }); // (the Sunscar's own: only there)
    std::uint32_t seed = restock * 2654435761u + (zone == Realm::Darkwood ? 0x9e3779b9u : zone == Realm::Sunscar ? 0x7f4a7c15u : 0x85ebca6bu);
    const auto next = [&seed](std::size_t n) { // a small shuffle that the same restock always repeats
        seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
        return std::size_t(seed % std::uint32_t(n));
    };
    const auto pick = [&next](std::vector<std::uint8_t> from, std::size_t n) {
        for (std::size_t i = from.size(); i > 1; --i) std::swap(from[i - 1], from[next(i)]);
        from.resize(std::min(n, from.size()));
        std::sort(from.begin(), from.end());
        return from;
    };
    std::vector<std::uint8_t> out;
    if (zone == Realm::Sunscar) { // the bazaar: the Sunscar's own goods, and the best of the rest
        out = pick(uncommon, 8);
        out.insert(out.end(), desert.begin(), desert.end());
        std::sort(out.begin(), out.end());
    } else if (zone == Realm::Darkwood) {
        out = pick(uncommon, 6);
        const auto few = pick(common, 4);
        out.insert(out.begin(), few.begin(), few.end());
    } else {
        out = common;
        const auto two = pick(uncommon, 2);
        out.insert(out.end(), two.begin(), two.end());
    }
    return out;
}

int BuyPrice(int gold, int chaMod) { return gold <= 0 ? 0 : std::max(1, int(std::lround(float(gold) * std::clamp(1.0f - 0.05f * float(chaMod), 0.6f, 1.4f)))); }
int SellPrice(int value, int chaMod) { return std::max(1, int(std::lround(float(value) * std::clamp(1.0f + 0.05f * float(chaMod), 0.6f, 1.4f)))); }
void EnsureAbilities(Progress& p, CharacterClass c) {
    if (!p.HasAbilities()) ClassAbilities(c, p.ability);
}
int DeathXpLoss(const Progress& p) {
    if (p.level >= kMaxLevel) return 0;
    return std::min<int>(int(p.xp), int(std::lround(float(XpForNext(p.level)) * kDeathXpLoss)));
}

UnitStats AbilityBonus(CharacterClass c, const Progress& progress) {
    Progress p = progress;
    EnsureAbilities(p, c);
    const int str = p.AbilityMod(Ability::Str), dex = p.AbilityMod(Ability::Dex), con = p.AbilityMod(Ability::Con),
              intl = p.AbilityMod(Ability::Int), wis = p.AbilityMod(Ability::Wis);
    UnitStats s{};
    const Ability key = KeyAbility(c);
    s.physAttack = 2 * (key == Ability::Dex ? dex : str);
    s.magicAttack = 2 * intl;
    s.magicDefense = 2 * wis;
    s.hp = con * (6 + 2 * (p.level - 1));
    s.speed = dex;
    s.ac = ArmorBase(c) + (c == CharacterClass::Knight ? 0 : dex) + (c == CharacterClass::Barbarian ? con : 0);
    s.toHit = Proficiency(p.level) + p.AbilityMod(key);
    return s;
}

const char* StatName(Stat s) {
    static const char* names[] = {"Vitality", "Strength", "Intellect", "Guard", "Spirit", "Speed"};
    return names[std::min<int>(int(s), 5)];
}
const char* StatEffect(Stat s) {
    static const char* effects[] = {"+12 Health", "+3 Physical Attack", "+3 Magic Attack", "+2 Physical Defense", "+2 Magic Defense", "+1 Speed"};
    return effects[std::min<int>(int(s), 5)];
}

int MonsterXp(MonsterKind k) {
    static const int xp[] = {30, 15, 22, 25, 24, 27, 32, 36};
    return xp[std::min(int(k), int(MonsterKind::Count) - 1)];
}

int GainXp(Progress& p, int xp) {
    int levels = 0;
    if (p.level >= kMaxLevel) return 0;
    p.xp += std::uint32_t(std::max(0, xp));
    while (p.level < kMaxLevel && p.xp >= XpForNext(p.level)) {
        p.xp -= XpForNext(p.level);
        ++p.level;
        ++p.points;
        if (IsAsiLevel(p.level)) p.asi = std::uint8_t(p.asi + kAsiPoints);
        ++levels;
    }
    if (p.level >= kMaxLevel) p.xp = 0;
    return levels;
}

const char* SlotName(ItemSlot s) {
    static const char* names[] = {"Main Hand", "Chest", "Amulet", "Head", "Off Hand", "Arms", "Legs", "Feet", "Right Ring", "Left Ring", "Belt"};
    return names[std::min<int>(int(s), int(ItemSlot::Count) - 1)];
}

std::uint8_t StartMainHand(CharacterClass cls) {
    static constexpr std::uint8_t ids[] = {1, 1, 16, 2, 2}; // Iron Arms, Iron Arms, Apprentice Focus, Hunter's Arms x2
    return ids[std::min<int>(int(cls), int(std::size(ids)) - 1)];
}
std::uint8_t StartOffHand(CharacterClass cls) { return cls == CharacterClass::Knight ? 30 : 0; } // Wooden Buckler

namespace {
const ItemDef kItems[] = { // (new items go at the end: saved characters keep items by number)
    //  name                slot              rarity      pAtk mAtk pDef mDef hp spd value
    {"Iron Arms", ItemSlot::Weapon, Rarity::Common, 3, 0, 0, 0, 0, 0, 20},
    {"Hunter's Arms", ItemSlot::Weapon, Rarity::Common, 2, 0, 0, 0, 0, 1, 24},
    {"Bone-hewn Arms", ItemSlot::Weapon, Rarity::Common, 4, 0, -1, 0, 0, 0, 22},
    {"Leather Jerkin", ItemSlot::Armor, Rarity::Common, 0, 0, 2, 0, 0, 0, 20},
    {"Padded Coat", ItemSlot::Armor, Rarity::Common, 0, 0, 1, 0, 12, 0, 22},
    {"Traveller's Cloak", ItemSlot::Armor, Rarity::Common, 0, 0, 1, 1, 0, 1, 24},
    {"Bone Charm", ItemSlot::Charm, Rarity::Common, 0, 0, 1, 0, 8, 0, 18},
    {"Wolf Fang", ItemSlot::Charm, Rarity::Common, 2, 0, 0, 0, 0, 0, 18},
    {"Swift Anklet", ItemSlot::Charm, Rarity::Common, 0, 0, 0, 0, 0, 1, 22},
    {"Steel Arms", ItemSlot::Weapon, Rarity::Uncommon, 6, 0, 0, 0, 0, 0, 60},
    {"Duelist's Arms", ItemSlot::Weapon, Rarity::Uncommon, 4, 0, 0, 0, 0, 2, 70},
    {"Chain Hauberk", ItemSlot::Armor, Rarity::Uncommon, 0, 0, 4, 0, 10, 0, 65},
    {"Warden's Plate", ItemSlot::Armor, Rarity::Uncommon, 0, 0, 6, 1, 0, -1, 65},
    {"Ember Charm", ItemSlot::Charm, Rarity::Uncommon, 2, 2, 0, 0, 0, 1, 70},
    {"Keep Signet", ItemSlot::Charm, Rarity::Uncommon, 0, 0, 2, 2, 25, 0, 70},
    {"Apprentice Focus", ItemSlot::Weapon, Rarity::Common, 0, 3, 0, 0, 0, 0, 20},
    {"Warded Robe", ItemSlot::Armor, Rarity::Common, 0, 0, 0, 2, 6, 0, 22},
    {"Rune Charm", ItemSlot::Charm, Rarity::Common, 0, 2, 0, 0, 0, 0, 18},
    {"Spirit Beads", ItemSlot::Charm, Rarity::Common, 0, 0, 0, 2, 0, 0, 18},
    {"Stormcaller Focus", ItemSlot::Weapon, Rarity::Uncommon, 0, 6, 0, 0, 0, 0, 60},
    {"Mage-ward Mantle", ItemSlot::Armor, Rarity::Uncommon, 0, 0, 2, 5, 0, 0, 65},
    // made at the smith (never dropped)
    {"Ironbound Arms", ItemSlot::Weapon, Rarity::Rare, 8, 0, 0, 0, 0, 0, 90},
    {"Runed Focus", ItemSlot::Weapon, Rarity::Rare, 0, 8, 0, 0, 0, 0, 90},
    {"Emberforged Arms", ItemSlot::Weapon, Rarity::Rare, 10, 10, 0, 0, 0, 1, 160},
    {"Bone Mail", ItemSlot::Armor, Rarity::Rare, 0, 0, 6, 1, 15, 0, 95},
    {"Emberward Plate", ItemSlot::Armor, Rarity::Rare, 0, 0, 7, 5, 25, 0, 160},
    {"Bone Talisman", ItemSlot::Charm, Rarity::Rare, 0, 0, 1, 1, 15, 2, 95},
    {"Ember Heart", ItemSlot::Charm, Rarity::Rare, 4, 4, 0, 0, 20, 1, 160},
    // head gear (shows on the hero; never dropped, not yet made at the smith)
    {"Iron Barbute", ItemSlot::Head, Rarity::Rare, 0, 0, 3, 1, 10, 0, 85},
    // off hands, arms, legs, feet, rings and belts (dropped by skeletons like the rest)
    {"Wooden Buckler", ItemSlot::OffHand, Rarity::Common, 0, 0, 2, 0, 0, 0, 20},
    {"Leather Bracers", ItemSlot::Arms, Rarity::Common, 1, 0, 1, 0, 0, 0, 18},
    {"Cloth Leggings", ItemSlot::Legs, Rarity::Common, 0, 0, 1, 0, 6, 0, 18},
    {"Worn Boots", ItemSlot::Feet, Rarity::Common, 0, 0, 0, 0, 0, 1, 20},
    {"Copper Ring", ItemSlot::Ring, Rarity::Common, 0, 0, 0, 0, 8, 0, 18},
    {"Rope Belt", ItemSlot::Belt, Rarity::Common, 0, 0, 1, 1, 0, 0, 16},
    {"Iron Kite Shield", ItemSlot::OffHand, Rarity::Uncommon, 0, 0, 4, 1, 0, -1, 62},
    {"Studded Bracers", ItemSlot::Arms, Rarity::Uncommon, 2, 0, 1, 0, 0, 0, 60},
    {"Chain Leggings", ItemSlot::Legs, Rarity::Uncommon, 0, 0, 3, 0, 8, 0, 62},
    {"Fleetfoot Boots", ItemSlot::Feet, Rarity::Uncommon, 0, 0, 0, 0, 0, 2, 70},
    {"Silver Ring", ItemSlot::Ring, Rarity::Uncommon, 0, 2, 0, 1, 0, 0, 64},
    {"Warrior's Belt", ItemSlot::Belt, Rarity::Uncommon, 1, 0, 0, 0, 12, 0, 60},
    // swords, by metal (one blade; the metal is its look). Common and uncommon drop; rare ones are smith-made.
    {"Iron Sword", ItemSlot::MainHand, Rarity::Common, 4, 0, 0, 0, 0, 0, 24},              // 42
    {"Steel Sword", ItemSlot::MainHand, Rarity::Common, 5, 0, 0, 0, 0, 0, 30},             // 43
    {"Silver Sword", ItemSlot::MainHand, Rarity::Uncommon, 5, 2, 0, 0, 0, 1, 72},          // 44
    {"Ebony Sword", ItemSlot::MainHand, Rarity::Uncommon, 8, 0, 1, 0, 0, -1, 76},          // 45
    {"Mithril Sword", ItemSlot::MainHand, Rarity::Uncommon, 7, 0, 1, 0, 0, 1, 80},         // 46
    {"Starmetal Sword", ItemSlot::MainHand, Rarity::Rare, 12, 0, 0, 0, 0, 0, 150},         // 47
    {"Celestial Bronze Sword", ItemSlot::MainHand, Rarity::Rare, 10, 3, 1, 1, 0, 0, 165}, // 48
    {"Orichalcum Sword", ItemSlot::MainHand, Rarity::Rare, 10, 5, 1, 2, 0, 0, 180},       // 49
    // bows, by wood (two-handed: held in the left hand, the Off Hand stays empty)
    {"Elm Bow", ItemSlot::MainHand, Rarity::Common, 4, 0, 0, 0, 0, 1, 24},         // 50
    {"Oak Bow", ItemSlot::MainHand, Rarity::Common, 5, 0, 0, 0, 0, 0, 30},         // 51
    {"Heartwood Bow", ItemSlot::MainHand, Rarity::Uncommon, 6, 0, 0, 2, 0, 0, 72}, // 52
    {"Darkwood Bow", ItemSlot::MainHand, Rarity::Uncommon, 7, 0, 0, 0, 0, 1, 76},  // 53
    {"Ironwood Bow", ItemSlot::MainHand, Rarity::Uncommon, 9, 0, 1, 0, 0, -1, 78}, // 54
    {"Livewood Bow", ItemSlot::MainHand, Rarity::Rare, 10, 0, 0, 1, 20, 0, 160},   // 55
    {"Bloodwood Bow", ItemSlot::MainHand, Rarity::Rare, 12, 0, 1, 1, 0, 0, 170},   // 56
    // the Sunscar's own (dropped only there; the first two sold at the Palmwell Bazaar too)
    {"Scarab Amulet", ItemSlot::Charm, Rarity::Uncommon, 2, 2, 1, 1, 15, 1, 95},    // 57
    {"Sunscale Mail", ItemSlot::Armor, Rarity::Uncommon, 0, 0, 6, 3, 15, 0, 95},    // 58
    {"Pharaoh's Signet", ItemSlot::Ring, Rarity::Rare, 3, 3, 1, 2, 20, 1, 190},     // 59
    {"Kingsguard Sash", ItemSlot::Belt, Rarity::Rare, 3, 0, 3, 2, 30, 0, 190},      // 60
};
// (item ids: the list above, counted from 1)
const Recipe kRecipes[] = {
    //  kind             result                    where          wood stone iron herb bone ember  gold
    {CraftKind::Tool, std::uint8_t(Tool::Pickaxe), Place::Smith, {3, 3, 0, 0, 0, 0}, 0},
    {CraftKind::Tool, std::uint8_t(Tool::Axe), Place::Smith, {2, 2, 2, 0, 0, 0}, 0},
    {CraftKind::Tool, std::uint8_t(Tool::Sickle), Place::Smith, {2, 0, 2, 0, 0, 0}, 0},
    {CraftKind::Item, 1, Place::Smith, {1, 0, 2, 0, 0, 0}, 5},   // Iron Arms
    {CraftKind::Item, 16, Place::Smith, {3, 0, 0, 1, 0, 0}, 5},  // Apprentice Focus
    {CraftKind::Item, 4, Place::Smith, {0, 0, 1, 2, 2, 0}, 5},   // Leather Jerkin
    {CraftKind::Item, 7, Place::Smith, {0, 1, 0, 0, 3, 0}, 5},   // Bone Charm
    {CraftKind::Item, 22, Place::Smith, {3, 0, 6, 0, 3, 0}, 30}, // Ironbound Arms
    {CraftKind::Item, 23, Place::Smith, {5, 2, 2, 3, 3, 0}, 30}, // Runed Focus
    {CraftKind::Item, 25, Place::Smith, {0, 2, 5, 0, 8, 0}, 30}, // Bone Mail
    {CraftKind::Item, 27, Place::Smith, {0, 2, 1, 3, 6, 0}, 30}, // Bone Talisman
    {CraftKind::Item, 24, Place::Smith, {4, 0, 8, 0, 4, 2}, 80}, // Emberforged Arms
    {CraftKind::Item, 26, Place::Smith, {0, 6, 8, 0, 6, 2}, 80}, // Emberward Plate
    {CraftKind::Item, 28, Place::Smith, {0, 0, 2, 4, 4, 3}, 80}, // Ember Heart
    {CraftKind::Item, 42, Place::Smith, {1, 0, 3, 0, 0, 0}, 8},   // Iron Sword
    {CraftKind::Item, 47, Place::Smith, {2, 0, 8, 0, 2, 3}, 100}, // Starmetal Sword
    {CraftKind::Item, 48, Place::Smith, {2, 4, 6, 2, 0, 3}, 110}, // Celestial Bronze Sword
    {CraftKind::Item, 49, Place::Smith, {2, 2, 8, 0, 0, 4}, 140}, // Orichalcum Sword
    {CraftKind::Item, 50, Place::Smith, {3, 0, 0, 1, 0, 0}, 6},   // Elm Bow
    {CraftKind::Item, 55, Place::Smith, {8, 0, 0, 4, 0, 3}, 110}, // Livewood Bow
    {CraftKind::Item, 56, Place::Smith, {8, 0, 0, 0, 4, 4}, 140}, // Bloodwood Bow
    {CraftKind::Potion, 0, Place::Inn, {0, 0, 0, 3, 0, 0}, 0},   // brewed from herbs
};
} // namespace

int ItemCount() { return int(std::size(kItems)); }

const char* ToolName(Tool t) {
    static const char* names[] = {"Woodcutter's Axe", "Pickaxe", "Sickle"};
    return names[int(t) % int(Tool::Count)];
}
Tool NodeTool(NodeKind k) { return k == NodeKind::Tree ? Tool::Axe : k == NodeKind::Herb ? Tool::Sickle : Tool::Pickaxe; }
int GatherYield(const Gear& gear, NodeKind k) {
    const bool tool = gear.Has(NodeTool(k));
    if (k == NodeKind::Ore) return tool ? 2 : 0;
    return tool ? 2 : 1;
}
int RecipeCount() { return int(std::size(kRecipes)); }
const Recipe& GetRecipe(int index) { return kRecipes[std::clamp(index, 0, RecipeCount() - 1)]; }
std::string RecipeName(const Recipe& r) {
    if (r.kind == CraftKind::Tool) return ToolName(Tool(r.result));
    if (r.kind == CraftKind::Potion) return "Potion";
    const ItemDef* item = Item(r.result);
    return item ? item->name : "?";
}
const char* CraftBlocked(const Gear& gear, int potions, const Recipe& r, int chaMod) {
    static const char* lacking[] = {"Not enough Wood", "Not enough Stone", "Not enough Iron", "Not enough Herbs", "Not enough Bone", "Not enough Ember Cores"};
    if (r.kind == CraftKind::Tool && gear.Has(Tool(r.result))) return "You already have one";
    if (r.kind == CraftKind::Potion && potions >= kPotionsMax) return "You can't carry more potions";
    if (r.kind == CraftKind::Item && int(gear.bag.size()) >= kBagMax) return "Your bag is full";
    for (int m = 0; m < int(Mat::Count); ++m)
        if (gear.mats[m] < r.cost[m]) return lacking[m];
    if (gear.gold < std::uint32_t(BuyPrice(r.gold, chaMod))) return "Not enough gold";
    return nullptr;
}
void PayFor(Gear& gear, const Recipe& r, int chaMod) {
    for (int m = 0; m < int(Mat::Count); ++m) gear.mats[m] = std::uint16_t(gear.mats[m] - r.cost[m]);
    gear.gold -= std::uint32_t(BuyPrice(r.gold, chaMod));
}
UnitStats BossStats(UnitStats s) {
    s.hp = int(std::lround(float(s.hp) * 3.4f));
    s.physAttack = int(std::lround(float(s.physAttack) * 1.35f));
    s.magicAttack = int(std::lround(float(s.magicAttack) * 1.35f));
    s.physDefense += 5, s.magicDefense += 5, s.speed += 1, s.move += 1;
    s.ac += 3, s.toHit += 3;
    return s;
}
UnitStats WorldBossStats(UnitStats s, int pool) {
    s = BossStats(s);
    s.hp = pool;
    s.physAttack = int(std::lround(float(s.physAttack) * 1.2f));
    s.magicAttack = int(std::lround(float(s.magicAttack) * 1.2f));
    s.physDefense += 3, s.magicDefense += 3, s.ac += 1;
    return s;
}

UnitStats EliteStats(UnitStats s) {
    s.hp = int(std::lround(float(s.hp) * 1.8f));
    s.physAttack = int(std::lround(float(s.physAttack) * 1.25f));
    s.magicAttack = int(std::lround(float(s.magicAttack) * 1.25f));
    s.physDefense += 3, s.magicDefense += 3, s.speed += 1;
    s.ac += 1, s.toHit += 1;
    return s;
}
const ItemDef* Item(std::uint8_t id) { return id >= 1 && id <= ItemCount() ? &kItems[id - 1] : nullptr; }

const char* ItemLore(std::uint8_t id) {
    switch (id) {
    case 42: return "Mined deep underground and forged at low heat to keep its nature, this iron is no stronger than steel against "
                    "ordinary weapons - but it is uniquely deadly to fairies, demons and magical creatures.";
    case 43: return "Honest, well-tempered steel: it holds an edge, takes a beating, and asks for nothing in return.";
    case 44: return "A cousin of mithril, prized for its lightness and for how well it holds an enchantment. It shrugs off "
                    "corrosion and outlasts ordinary steel.";
    case 45: return "Said to be the crystallised blood of a dead god: pitch-black volcanic glass-metal, far stronger and heavier "
                    "than steel, and only the most skilled smiths can work it.";
    case 46: return "Dwarf-mined, silvery, lighter than silk yet harder than tempered steel. It never tarnishes, and it turns "
                    "blows that would pierce ordinary plate.";
    case 47: return "Iron from a fallen star, harder and sharper than any earthly steel. Legendary blades of it cleave through "
                    "armor and wound even magical creatures.";
    case 48: return "Forged by gods and cyclopes: deadly to monsters, all but unbreakable by mortal weapons. It keeps its edge "
                    "forever and carries divine power.";
    case 49: return "The reddish-gold metal of Atlantis and the old gods - all but indestructible. It channels magic "
                    "effortlessly and scorns mundane harm.";
    case 50: return "A plain, springy elm stave: cheap to make, quick to draw, and the first bow most hunters ever own.";
    case 51: return "Sturdy oak, slow to season and slower to break - a heavier pull, and a harder-hitting arrow.";
    case 52: return "The dense core of an ancient, spirit-touched tree. Naturally armored, it turns aside iron and resists magic.";
    case 53: return "As hard as oak at half the weight, prized for masterwork bows: all the power, none of the burden.";
    case 54: return "As heavy, dense and hard as forged iron. Druids carry it into battle without breaking their vows "
                    "against metal.";
    case 55: return "Timber that stays alive after it is cut: it slowly heals its own cracks and splinters, and can hardly "
                    "be destroyed for good.";
    case 56: return "Sacred to the old gods, bone-white with blood-red leaves. All but immune to rot and fire: an eternal "
                    "wood, and the finest for bows.";
    default: return nullptr;
    }
}

bool TwoHanded(std::uint8_t id) { return id >= 50 && id <= 56; } // (the bows)

std::string ItemBonuses(const ItemDef& item) {
    std::string out;
    const auto add = [&](int v, const char* what) {
        if (!v) return;
        if (!out.empty()) out += ", ";
        out += (v > 0 ? "+" : "") + std::to_string(v) + " " + what;
    };
    add(item.physAttack, "Phys Attack");
    add(item.magicAttack, "Magic Attack");
    add(item.physDefense, "Phys Defense");
    add(item.magicDefense, "Magic Defense");
    add(item.hp, "Health");
    add(item.speed, "Speed");
    return out;
}

UnitStats GearBonus(const Gear& gear) {
    UnitStats s{};
    for (std::uint8_t id : gear.equipped)
        if (const ItemDef* item = Item(id)) {
            s.physAttack += item->physAttack, s.magicAttack += item->magicAttack;
            s.physDefense += item->physDefense, s.magicDefense += item->magicDefense;
            s.hp += item->hp, s.speed += item->speed;
        }
    return s;
}

UnitStats HeroStats(CharacterClass c, const Progress& p, const Gear& gear) {
    UnitStats s = HeroStats(c, p);
    const UnitStats g = GearBonus(gear);
    s.physAttack = std::max(0, s.physAttack + g.physAttack);
    s.magicAttack = std::max(0, s.magicAttack + g.magicAttack);
    s.physDefense = std::max(0, s.physDefense + g.physDefense);
    s.magicDefense = std::max(0, s.magicDefense + g.magicDefense);
    s.hp += g.hp;
    s.speed = std::max(1, s.speed + g.speed);
    s.ac += (std::max(0, g.physDefense) + 1) / 3; // armour worth wearing turns blows aside
    return s;
}

UnitStats MonsterStats(MonsterKind k) {
    switch (k) { //                          hp  pAtk mAtk pDef mDef spd move jump range magic
        case MonsterKind::Warrior: return {70, 22, 4, 10, 4, 7, 3, 2, 1, false};
        case MonsterKind::Minion: return {40, 15, 3, 4, 3, 9, 4, 2, 1, false};
        case MonsterKind::Rogue: return {50, 19, 4, 6, 5, 11, 5, 3, 1, false};
        case MonsterKind::Wolf: return {52, 20, 2, 6, 4, 13, 6, 2, 1, false};   // fast, far-ranging; hunts in packs (more harm beside a packmate)
        case MonsterKind::Spider: return {48, 17, 4, 7, 7, 9, 4, 4, 1, false};  // climbs anything; its venom slows
        case MonsterKind::Scorpion: return {78, 23, 2, 14, 6, 8, 4, 2, 2, false}; // armoured; its sting reaches over a tile
        case MonsterKind::Mummy: return {112, 25, 4, 9, 12, 5, 3, 1, 1, false}; // slow and hard to kill; its touch drains life
        default: return {45, 6, 22, 4, 10, 8, 3, 1, 4, true}; // Mage
    }
}

UnitStats MonsterStats(MonsterKind k, int level) {
    UnitStats s = MonsterStats(k);
    const float scale = 1.0f + 0.15f * float(level - 1);
    s.hp = int(std::lround(float(s.hp) * scale));
    s.physAttack = int(std::lround(float(s.physAttack) * scale));
    s.magicAttack = int(std::lround(float(s.magicAttack) * scale));
    s.physDefense += level - 1;
    s.magicDefense += level - 1;
    static const int armor[] = {14, 12, 13, 11, 12, 13, 16, 12}; // Warrior, Minion, Rogue, Mage, Wolf, Spider, Scorpion, Mummy
    s.ac = armor[std::min(int(k), int(MonsterKind::Count) - 1)] + (level - 1) / 2;
    s.toHit = 2 + level;
    return s;
}
int MonsterXp(MonsterKind k, int level) { return int(std::lround(float(MonsterXp(k)) * (1.0f + 0.3f * float(level - 1)))); }

UnitStats HeroStats(CharacterClass c, const Progress& p) {
    UnitStats s = ClassBase(c);
    const UnitStats a = AbilityBonus(c, p);
    s.hp += a.hp;
    s.physAttack += a.physAttack;
    s.magicAttack += a.magicAttack;
    s.magicDefense += a.magicDefense;
    s.speed = std::max(3, s.speed + a.speed);
    s.ac = a.ac;
    s.toHit = a.toHit;
    s.hp += kHpPerLevel * (p.level - 1) + 12 * p.spent[int(Stat::Vitality)];
    s.physAttack += 3 * p.spent[int(Stat::Strength)];
    s.magicAttack += 3 * p.spent[int(Stat::Intellect)];
    s.physDefense += 2 * p.spent[int(Stat::Guard)];
    s.magicDefense += 2 * p.spent[int(Stat::Spirit)];
    s.speed += p.spent[int(Stat::Speed)];
    return s;
}

float FacingYaw(int facing) {
    static const int dx[] = {1, 0, -1, 0}, dz[] = {0, 1, 0, -1};
    return std::atan2(-float(dx[facing & 3]), -float(dz[facing & 3]));
}

int FacingToward(int di, int dj) {
    if (std::abs(di) >= std::abs(dj)) return di >= 0 ? 0 : 2;
    return dj >= 0 ? 1 : 3;
}

BattleUnit BattleUnit::Make(std::uint8_t side, std::uint16_t id, std::uint8_t kind) {
    BattleUnit u;
    u.side = side;
    u.id = id;
    u.kind = kind;
    u.stats = side == kHeroes ? HeroStats(CharacterClass(std::min<int>(kind, int(CharacterClass::Count) - 1))) : MonsterStats(MonsterKindOf(kind), 1);
    u.hp = u.maxHp = std::int16_t(u.stats.hp);
    u.potions = side == kHeroes ? kPotionsStart : 0;
    return u;
}

namespace rules {

int Find(const std::vector<BattleUnit>& units, std::uint8_t side, std::uint16_t id) {
    for (std::size_t k = 0; k < units.size(); ++k)
        if (units[k].side == side && units[k].id == id) return int(k);
    return -1;
}

int UnitAt(const std::vector<BattleUnit>& units, int tile) {
    for (std::size_t k = 0; k < units.size(); ++k)
        if (units[k].alive && units[k].Tile() == tile) return int(k);
    return -1;
}

Reach Reachable(const BattleField& field, const std::vector<BattleUnit>& units, int self, int maxSteps) {
    Reach r;
    r.steps.fill(-1);
    r.prev.fill(-1);
    const BattleUnit& me = units[std::size_t(self)];
    const UnitStats stats = me.Stats();
    if (maxSteps < 0) maxSteps = stats.move;
    std::array<bool, kTiles> blocked{};
    for (const BattleUnit& u : units)
        if (u.alive && &u != &me) blocked[std::size_t(u.Tile())] = true;
    std::vector<int> queue{me.Tile()};
    r.steps[std::size_t(me.Tile())] = 0;
    static const int di[] = {1, 0, -1, 0}, dj[] = {0, 1, 0, -1};
    for (std::size_t q = 0; q < queue.size(); ++q) {
        const int t = queue[q], i = t % BattleField::kSize, j = t / BattleField::kSize;
        if (r.steps[std::size_t(t)] >= maxSteps) continue;
        for (int d = 0; d < 4; ++d) {
            const int ni = i + di[d], nj = j + dj[d];
            if (!field.IsFloor(ni, nj)) continue;
            const int n = BattleField::Index(ni, nj);
            if (r.steps[std::size_t(n)] >= 0 || blocked[std::size_t(n)]) continue;
            if (std::abs(int(field.height[std::size_t(n)]) - int(field.height[std::size_t(t)])) > stats.jump) continue;
            r.steps[std::size_t(n)] = std::int16_t(r.steps[std::size_t(t)] + 1);
            r.prev[std::size_t(n)] = std::int16_t(t);
            queue.push_back(n);
        }
    }
    return r;
}

std::vector<int> PathTo(const Reach& reach, int tile) {
    std::vector<int> path;
    if (tile < 0 || tile >= kTiles || reach.steps[std::size_t(tile)] <= 0) return path;
    for (int t = tile; reach.prev[std::size_t(t)] >= 0; t = reach.prev[std::size_t(t)]) path.push_back(t);
    std::reverse(path.begin(), path.end());
    return path;
}

bool IsRim(const BattleField& field, int i, int j) {
    if (!field.IsFloor(i, j)) return false;
    for (int dj = -1; dj <= 1; ++dj)
        for (int di = -1; di <= 1; ++di)
            if (glm::length(glm::vec2(float(i + di) - BattleField::kHalf, float(j + dj) - BattleField::kHalf)) > kBubbleRadius - 0.45f) return true;
    return false;
}

bool ClearShot(const BattleField& field, int fromI, int fromJ, int toI, int toJ) {
    const glm::vec2 a(float(fromI) + 0.5f, float(fromJ) + 0.5f), b(float(toI) + 0.5f, float(toJ) + 0.5f);
    const int steps = std::max(1, int(std::ceil(glm::distance(a, b) * 5.0f)));
    for (int n = 1; n < steps; ++n) { // every tile the line crosses between the two ends
        const glm::vec2 p = glm::mix(a, b, float(n) / float(steps));
        const int i = int(std::floor(p.x)), j = int(std::floor(p.y));
        if ((i == fromI && j == fromJ) || (i == toI && j == toJ)) continue;
        if (field.BlocksShots(i, j)) return false;
    }
    return true;
}

bool CanAttack(const BattleField& field, const BattleUnit& attacker, int fromI, int fromJ, const BattleUnit& target) {
    if (!InReach(field, attacker, fromI, fromJ, target)) return false;
    return attacker.Stats().range == 1 || ClearShot(field, fromI, fromJ, target.i, target.j); // arrows and spells need a clear line
}

bool InReach(const BattleField& field, const BattleUnit& attacker, int fromI, int fromJ, const BattleUnit& target) {
    if (!target.alive || !attacker.alive || target.side == attacker.side) return false;
    const int d = std::abs(target.i - fromI) + std::abs(target.j - fromJ);
    const int range = attacker.Stats().range;
    if (d < 1 || d > range) return false;
    if (range == 1) { // a blade can't reach up or down a cliff
        const int dh = int(field.height[std::size_t(BattleField::Index(fromI, fromJ))]) - int(field.height[std::size_t(target.Tile())]);
        if (std::abs(dh) > 2) return false;
    }
    return true;
}

Hit Damage(const BattleField& field, const BattleUnit& attacker, int fromI, int fromJ, const BattleUnit& target) {
    Hit hit;
    const UnitStats a = attacker.Stats(), t = target.Stats();
    float damage = float(std::max(1, a.Attack() - t.DefenseAgainst(a) / 2)) * kHitDamageScale;
    const int dh = std::clamp(int(field.height[std::size_t(BattleField::Index(fromI, fromJ))]) - int(field.height[std::size_t(target.Tile())]), -2, 2);
    damage *= 1.0f + 0.1f * float(dh); // higher ground hits harder
    if (dh > 0) hit.flags |= kHitHigh;
    if (dh < 0) hit.flags |= kHitLow;
    // Where the blow lands: front, side (+15%) or back (+25%).
    static const int fx[] = {1, 0, -1, 0}, fz[] = {0, 1, 0, -1};
    const float dx = float(fromI - target.i), dz = float(fromJ - target.j);
    const float cosine = (dx * float(fx[target.facing & 3]) + dz * float(fz[target.facing & 3])) / std::max(0.01f, std::sqrt(dx * dx + dz * dz));
    if (cosine < -0.5f) damage *= 1.25f, hit.flags |= kHitBack;
    else if (cosine <= 0.5f) damage *= 1.15f, hit.flags |= kHitSide;
    hit.damage = std::max(1, int(std::lround(damage)));
    if (hit.damage >= target.hp) hit.flags |= kHitKill;
    return hit;
}

Odds AttackOdds(const BattleField& field, const BattleUnit& attacker, int fromI, int fromJ, const BattleUnit& target) {
    Odds o;
    o.bonus = attacker.Stats().toHit;
    o.ac = target.Stats().ac;
    const Hit where = Damage(field, attacker, fromI, fromJ, target);
    const int dh = std::clamp(int(field.height[std::size_t(BattleField::Index(fromI, fromJ))]) - int(field.height[std::size_t(target.Tile())]), -2, 2);
    o.bonus += dh; // +1 a step above, -1 a step below
    if (where.flags & kHitSide) o.bonus += 2;
    if (where.flags & kHitBack) o.advantage = true;
    return o;
}

float HitChance(const Odds& odds) {
    // A d20 hits on max(2, ac - bonus) or more (a 1 always misses, a 20 always hits).
    const int need = std::clamp(odds.ac - odds.bonus, 2, 20);
    const float one = float(21 - need) / 20.0f;
    return odds.advantage ? 1.0f - (1.0f - one) * (1.0f - one) : one;
}

float ExpectedDamage(const BattleField& field, const BattleUnit& attacker, int fromI, int fromJ, const BattleUnit& target) {
    const Odds odds = AttackOdds(field, attacker, fromI, fromJ, target);
    const float crit = odds.advantage ? 1.0f - 0.95f * 0.95f : 0.05f;
    return float(Damage(field, attacker, fromI, fromJ, target).damage) * (HitChance(odds) + crit); // (a crit lands double)
}

Hit Strike(const BattleField& field, const BattleUnit& attacker, int fromI, int fromJ, const BattleUnit& target, int d20a, int d20b, bool opportunity) {
    Hit hit = Damage(field, attacker, fromI, fromJ, target);
    const Odds odds = AttackOdds(field, attacker, fromI, fromJ, target);
    hit.natural = std::clamp(odds.advantage ? std::max(d20a, d20b) : d20a, 1, 20);
    hit.total = hit.natural + odds.bonus;
    if (opportunity) hit.flags |= kHitOpportunity;
    hit.flags &= std::uint8_t(~kHitKill);
    if (hit.natural == 1 || (hit.natural != 20 && hit.total < odds.ac)) {
        hit.damage = 0;
        hit.flags |= kHitMiss;
        return hit;
    }
    if (hit.natural == 20) hit.damage *= 2, hit.flags |= kHitCrit;
    if (hit.damage >= target.hp) hit.flags |= kHitKill;
    return hit;
}

Hit SkillDamage(const BattleField& field, const BattleUnit& attacker, const BattleUnit& target, const SkillDef& skill) {
    Hit hit = Damage(field, attacker, attacker.i, attacker.j, target);
    hit.damage = std::max(1, int(std::lround(float(hit.damage) * skill.power)));
    if (skill.effect == SkillEffect::Backstab && (hit.flags & (kHitSide | kHitBack))) hit.damage *= 2;
    hit.flags &= std::uint8_t(~kHitKill);
    if (hit.damage >= target.hp) hit.flags |= kHitKill;
    return hit;
}

Hit SkillStrike(const BattleField& field, const BattleUnit& attacker, const BattleUnit& target, const SkillDef& skill, int d20a, int d20b) {
    const int best = std::max(d20a, d20b);
    Hit hit = Strike(field, attacker, attacker.i, attacker.j, target, skill.advantage ? best : d20a, skill.advantage ? best : d20b, false);
    if (hit.flags & kHitMiss) return hit;
    hit.damage = std::max(1, int(std::lround(float(hit.damage) * skill.power)));
    if (skill.effect == SkillEffect::Backstab && (hit.flags & (kHitSide | kHitBack))) hit.damage *= 2, hit.flags |= kHitCrit;
    hit.flags &= std::uint8_t(~kHitKill);
    if (hit.damage >= target.hp) hit.flags |= kHitKill;
    return hit;
}

std::vector<int> SkillAlsoHits(const std::vector<BattleUnit>& units, int self, int target, const SkillDef& skill) {
    std::vector<int> out;
    if (self < 0 || self >= int(units.size())) return out;
    const BattleUnit& me = units[std::size_t(self)];
    for (int k = 0; k < int(units.size()); ++k) {
        const BattleUnit& u = units[std::size_t(k)];
        if (!u.alive || u.side == me.side || k == target) continue;
        if (skill.effect == SkillEffect::Around && std::abs(u.i - me.i) + std::abs(u.j - me.j) <= skill.reach) out.push_back(k);
        if (skill.effect == SkillEffect::Splash && target >= 0) {
            const BattleUnit& t = units[std::size_t(target)];
            if (std::abs(u.i - t.i) + std::abs(u.j - t.j) == 1) out.push_back(k);
        }
    }
    return out;
}

bool SkillValid(const BattleField& field, const std::vector<BattleUnit>& units, int self, int slot, int target) {
    if (self < 0 || self >= int(units.size()) || slot < 0 || slot >= kSkillSlots) return false;
    const BattleUnit& me = units[std::size_t(self)];
    if (!me.alive || me.side != kHeroes) return false;
    const SkillDef& s = ClassSkill(CharacterClass(me.kind), slot);
    switch (s.aim) {
        case SkillAim::Self:
            if (target != self) return false;
            return s.effect != SkillEffect::Around || !SkillAlsoHits(units, self, -1, s).empty(); // (nobody near: nothing to hit)
        case SkillAim::Ally: {
            if (target < 0 || target >= int(units.size())) return false;
            const BattleUnit& t = units[std::size_t(target)];
            return t.alive && t.side == me.side && t.hp < t.maxHp && std::abs(t.i - me.i) + std::abs(t.j - me.j) <= s.reach;
        }
        default: {
            if (target < 0 || target >= int(units.size())) return false;
            BattleUnit reach = me;
            reach.stats.range += s.reach;
            return CanAttack(field, reach, me.i, me.j, units[std::size_t(target)]);
        }
    }
}

bool Threatens(const BattleField& field, const BattleUnit& u, int i, int j) {
    if (!u.alive) return false;
    static const int fx[] = {1, 0, -1, 0}, fz[] = {0, 1, 0, -1};
    if (i != u.i + fx[u.facing & 3] || j != u.j + fz[u.facing & 3]) return false;
    if (!field.IsFloor(i, j)) return false;
    const int dh = int(field.height[std::size_t(BattleField::Index(i, j))]) - int(field.height[std::size_t(u.Tile())]);
    return std::abs(dh) <= 2; // (a blade's reach)
}

std::vector<Provoke> PathProvokes(const BattleField& field, const std::vector<BattleUnit>& units, int self, const std::vector<int>& path) {
    std::vector<Provoke> out;
    if (self < 0 || self >= int(units.size())) return out;
    const BattleUnit& me = units[std::size_t(self)];
    std::vector<bool> used(units.size(), false);
    int from = me.Tile();
    for (std::size_t step = 0; step < path.size(); ++step) {
        const int to = path[step];
        for (std::size_t k = 0; k < units.size(); ++k) {
            const BattleUnit& e = units[k];
            if (used[k] || !e.alive || !e.reaction || e.side == me.side) continue;
            const bool leaving = Threatens(field, e, from % BattleField::kSize, from / BattleField::kSize);
            const bool staying = to >= 0 && Threatens(field, e, to % BattleField::kSize, to / BattleField::kSize);
            if (leaving && !staying) out.push_back({int(step), int(k)}), used[k] = true;
        }
        from = to;
    }
    return out;
}

int NextUnit(std::vector<BattleUnit>& units) {
    for (int guard = 0; guard < 1000; ++guard) {
        int best = -1;
        for (std::size_t k = 0; k < units.size(); ++k)
            if (units[k].alive && units[k].ct >= 100 && (best < 0 || units[k].ct > units[std::size_t(best)].ct)) best = int(k);
        if (best >= 0) return best;
        bool any = false;
        for (BattleUnit& u : units)
            if (u.alive) u.ct = std::int16_t(u.ct + u.Stats().speed), any = true;
        if (!any) break;
    }
    return -1;
}

void EndTurn(BattleUnit& unit, bool moved, bool acted) {
    for (std::uint8_t& c : unit.cool) c = c > 0 ? std::uint8_t(c - 1) : 0; // abilities rest a turn
    // A full turn costs 100; holding back the move or the action brings the next turn sooner.
    unit.ct = std::int16_t(std::min(60, unit.ct - 100 + (moved ? 0 : 20) + (acted ? 0 : 20)));
}

std::vector<int> Preview(const std::vector<BattleUnit>& units, int current, int count) {
    std::vector<BattleUnit> sim = units;
    std::vector<int> order;
    if (current >= 0 && current < int(sim.size())) {
        order.push_back(current);
        EndTurn(sim[std::size_t(current)], true, true);
    }
    while (int(order.size()) < count) {
        const int k = NextUnit(sim);
        if (k < 0) break;
        order.push_back(k);
        EndTurn(sim[std::size_t(k)], true, true);
    }
    return order;
}

int FaceNearestEnemy(const std::vector<BattleUnit>& units, int self) {
    const BattleUnit& me = units[std::size_t(self)];
    int best = -1, bestD = 1 << 20;
    for (std::size_t k = 0; k < units.size(); ++k) {
        const BattleUnit& u = units[k];
        if (!u.alive || u.side == me.side) continue;
        const int d = std::abs(u.i - me.i) + std::abs(u.j - me.j);
        if (d < bestD) bestD = d, best = int(k);
    }
    if (best < 0) return me.facing;
    return FacingToward(units[std::size_t(best)].i - me.i, units[std::size_t(best)].j - me.j);
}

Plan Choose(const BattleField& field, const std::vector<BattleUnit>& units, int self, bool canMove, bool canAct) {
    Plan plan;
    const BattleUnit& me = units[std::size_t(self)];
    const UnitStats stats = me.Stats();
    if (canAct && me.potions > 0 && me.hp * 100 < me.maxHp * 35) {
        plan.potion = true;
        return plan;
    }
    const Reach reach = Reachable(field, units, self, canMove ? stats.move : 0);
    if (canAct) {
        // The best blow from any tile we can stand on this turn.
        float bestScore = -1.0f;
        for (int t = 0; t < kTiles; ++t) {
            if (reach.steps[std::size_t(t)] < 0) continue;
            const int i = t % BattleField::kSize, j = t / BattleField::kSize;
            for (std::size_t k = 0; k < units.size(); ++k) {
                if (!CanAttack(field, me, i, j, units[k])) continue;
                const Hit hit = Damage(field, me, i, j, units[k]);
                const float chance = HitChance(AttackOdds(field, me, i, j, units[k]));
                float score = ExpectedDamage(field, me, i, j, units[k]) * 10.0f + ((hit.flags & kHitKill) ? 500.0f * chance : 0.0f) - float(reach.steps[std::size_t(t)]) * 0.2f;
                if (t != me.Tile()) // walking out of an enemy's face costs a free blow
                    for (const Provoke& pv : PathProvokes(field, units, self, PathTo(reach, t)))
                        score -= ExpectedDamage(field, units[std::size_t(pv.unit)], units[std::size_t(pv.unit)].i, units[std::size_t(pv.unit)].j, me) * 40.0f;
                if (stats.range > 1) score += float(std::abs(units[k].i - i) + std::abs(units[k].j - j)) * 4.0f; // keep a distance
                if (score > bestScore) {
                    bestScore = score;
                    plan.target = int(k);
                    plan.moveTile = t == me.Tile() ? -1 : t;
                }
            }
        }
        if (plan.target >= 0) return plan;
    }
    if (!canMove || !canAct) return plan; // nothing to gain by walking after acting
    // Nobody in reach: walk towards the nearest spot we could strike from.
    const Reach far = Reachable(field, units, self, 999);
    int goal = -1;
    for (int t = 0; t < kTiles; ++t) {
        if (far.steps[std::size_t(t)] <= 0) continue;
        if (goal >= 0 && far.steps[std::size_t(t)] >= far.steps[std::size_t(goal)]) continue;
        const int i = t % BattleField::kSize, j = t / BattleField::kSize;
        for (const BattleUnit& u : units)
            if (CanAttack(field, me, i, j, u)) {
                goal = t;
                break;
            }
    }
    if (goal < 0) return plan;
    for (int t : PathTo(far, goal))
        if (far.steps[std::size_t(t)] <= stats.move) plan.moveTile = t;
    return plan;
}

} // namespace rules

// ------------------------------------------------------------------------------------------
// Messages
// ------------------------------------------------------------------------------------------
namespace {
void Put(Writer& w, UnitKey k) {
    w.U8(k.side);
    w.U16(k.id);
}
UnitKey Get(Reader& r) {
    UnitKey k;
    k.side = r.U8();
    k.id = r.U16();
    return k;
}
} // namespace

namespace wire {
Writer State(std::uint16_t battle, const std::vector<BattleUnit>& units) {
    Writer w(Msg::BattleState);
    w.U16(battle);
    w.U8(std::uint8_t(units.size()));
    for (const BattleUnit& u : units) {
        w.U8(u.side);
        w.U16(u.id);
        w.U8(u.kind);
        w.U8(u.level);
        w.U8(u.rank);
        w.U8(std::uint8_t(u.i));
        w.U8(std::uint8_t(u.j));
        w.U8(u.facing);
        w.I16(u.hp);
        w.I16(u.maxHp);
        w.U8(u.potions);
        w.U8(u.alive ? 1 : 0);
        w.I16(std::int16_t(u.stats.physAttack));
        w.I16(std::int16_t(u.stats.magicAttack));
        w.I16(std::int16_t(u.stats.physDefense));
        w.I16(std::int16_t(u.stats.magicDefense));
        w.U8(std::uint8_t(u.stats.speed));
        w.U8(std::uint8_t(u.stats.move));
        w.U8(std::uint8_t(u.stats.jump));
        w.U8(std::uint8_t(u.stats.range));
        w.U8(u.stats.magic ? 1 : 0);
        w.U8(std::uint8_t(std::clamp(u.stats.ac, 0, 255)));
        w.U8(std::uint8_t(std::clamp(u.stats.toHit, 0, 255)));
    }
    return w;
}
Writer Turn(std::uint16_t battle, UnitKey unit, float seconds, bool moved, bool acted, const std::vector<UnitKey>& order,
           const std::array<std::uint8_t, 3>& cool) {
    Writer w(Msg::BattleTurn);
    w.U16(battle);
    Put(w, unit);
    w.F32(seconds);
    w.U8(moved);
    w.U8(acted);
    w.U8(std::uint8_t(order.size()));
    for (UnitKey k : order) Put(w, k);
    for (std::uint8_t c : cool) w.U8(c);
    return w;
}
Writer Skill(std::uint16_t battle, UnitKey unit, int slot) {
    Writer w(Msg::BattleSkill);
    w.U16(battle);
    Put(w, unit);
    w.U8(std::uint8_t(slot));
    return w;
}
Writer Moved(std::uint16_t battle, UnitKey unit, std::uint8_t facing, const std::vector<int>& tiles) {
    Writer w(Msg::BattleMoved);
    w.U16(battle);
    Put(w, unit);
    w.U8(facing);
    w.U8(std::uint8_t(tiles.size()));
    for (int t : tiles) {
        w.U8(std::uint8_t(t % BattleField::kSize));
        w.U8(std::uint8_t(t / BattleField::kSize));
    }
    return w;
}
Writer Hit(std::uint16_t battle, UnitKey attacker, UnitKey target, int damage, int hpLeft, std::uint8_t flags, std::uint8_t facing, int natural, int total) {
    Writer w(Msg::BattleHit);
    w.U16(battle);
    Put(w, attacker);
    Put(w, target);
    w.I16(std::int16_t(damage));
    w.I16(std::int16_t(hpLeft));
    w.U8(flags);
    w.U8(facing);
    w.U8(std::uint8_t(std::clamp(natural, 0, 255)));
    w.U8(std::uint8_t(std::clamp(total, 0, 255)));
    return w;
}
Writer Heal(std::uint16_t battle, UnitKey unit, int amount, int hp, std::uint8_t potions) {
    Writer w(Msg::BattleHeal);
    w.U16(battle);
    Put(w, unit);
    w.I16(std::int16_t(amount));
    w.I16(std::int16_t(hp));
    w.U8(potions);
    return w;
}
Writer Face(std::uint16_t battle, UnitKey unit, std::uint8_t facing) {
    Writer w(Msg::BattleFace);
    w.U16(battle);
    Put(w, unit);
    w.U8(facing);
    return w;
}
Writer Act(BattleAction action, int i, int j, UnitKey target) {
    Writer w(Msg::BattleAct);
    w.U8(std::uint8_t(action));
    w.U8(std::uint8_t(i));
    w.U8(std::uint8_t(j));
    Put(w, target);
    return w;
}
} // namespace wire

bool ParseBattleEvent(Msg type, Reader& r, BattleEvent& e) {
    e.type = type;
    switch (type) {
        case Msg::BattleState: {
            e.battle = r.U16();
            const int n = r.U8();
            for (int k = 0; k < n; ++k) {
                BattleUnit u;
                u.side = r.U8();
                u.id = r.U16();
                u.kind = std::uint8_t(std::min<int>(r.U8(), u.side == kHeroes ? int(CharacterClass::Count) - 1 : int(MonsterKind::Count) - 1));
                u.level = r.U8();
                u.rank = r.U8();
                u.i = std::int8_t(std::min<int>(r.U8(), BattleField::kSize - 1));
                u.j = std::int8_t(std::min<int>(r.U8(), BattleField::kSize - 1));
                u.facing = r.U8() & 3;
                u.hp = r.I16();
                u.maxHp = r.I16();
                u.potions = r.U8();
                u.alive = r.U8() != 0;
                u.stats.physAttack = r.I16();
                u.stats.magicAttack = r.I16();
                u.stats.physDefense = r.I16();
                u.stats.magicDefense = r.I16();
                u.stats.speed = std::max<int>(1, r.U8());
                u.stats.move = r.U8();
                u.stats.jump = r.U8();
                u.stats.range = std::max<int>(1, r.U8());
                u.stats.magic = r.U8() != 0;
                u.stats.ac = r.U8();
                u.stats.toHit = r.U8();
                u.stats.hp = u.maxHp;
                e.units.push_back(u);
            }
            break;
        }
        case Msg::BattleTurn: {
            e.battle = r.U16();
            e.unit = Get(r);
            e.seconds = r.F32();
            e.moved = r.U8() != 0;
            e.acted = r.U8() != 0;
            const int n = r.U8();
            for (int k = 0; k < n; ++k) e.order.push_back(Get(r));
            for (std::uint8_t& c : e.cool) c = r.U8();
            break;
        }
        case Msg::BattleSkill: {
            e.battle = r.U16();
            e.unit = Get(r);
            e.slot = std::min<int>(r.U8(), kSkillSlots - 1);
            break;
        }
        case Msg::BattleMoved: {
            e.battle = r.U16();
            e.unit = Get(r);
            e.facing = r.U8() & 3;
            const int n = r.U8();
            for (int k = 0; k < n * 2; ++k) e.path.push_back(std::uint8_t(std::min<int>(r.U8(), BattleField::kSize - 1)));
            break;
        }
        case Msg::BattleHit:
            e.battle = r.U16();
            e.unit = Get(r);
            e.target = Get(r);
            e.amount = r.I16();
            e.hp = r.I16();
            e.flags = r.U8();
            e.facing = r.U8() & 3;
            e.natural = r.U8();
            e.total = r.U8();
            break;
        case Msg::BattleHeal:
            e.battle = r.U16();
            e.unit = Get(r);
            e.amount = r.I16();
            e.hp = r.I16();
            e.potions = r.U8();
            break;
        case Msg::BattleFace:
            e.battle = r.U16();
            e.unit = Get(r);
            e.facing = r.U8() & 3;
            break;
        default: return false;
    }
    return r.Ok();
}

void BattleMirror::Apply(const BattleEvent& e) {
    if (e.battle != id) return;
    auto unit = [&](UnitKey k) -> BattleUnit* {
        const int n = rules::Find(units, k.side, k.id);
        return n >= 0 ? &units[std::size_t(n)] : nullptr;
    };
    switch (e.type) {
        case Msg::BattleState: units = e.units; break;
        case Msg::BattleTurn:
            if (BattleUnit* u = unit(e.unit)) u->reaction = true, u->cool = e.cool; // its opportunity attack is back
            turn = e.unit;
            hasTurn = true;
            moved = e.moved;
            acted = e.acted;
            turnLeft = e.seconds;
            order = e.order;
            break;
        case Msg::BattleMoved:
            if (BattleUnit* u = unit(e.unit); u && e.path.size() >= 2) {
                u->i = std::int8_t(e.path[e.path.size() - 2]);
                u->j = std::int8_t(e.path.back());
                u->facing = e.facing;
                if (e.unit == turn) moved = true;
            }
            break;
        case Msg::BattleHit:
            if (BattleUnit* a = unit(e.unit)) {
                a->facing = e.facing;
                if (e.flags & kHitOpportunity) a->reaction = false;
            }
            if (BattleUnit* t = unit(e.target)) {
                t->hp = std::int16_t(e.hp);
                if (e.hp <= 0) t->alive = false;
            }
            if (e.unit == turn && !(e.flags & kHitOpportunity)) acted = true;
            break;
        case Msg::BattleHeal:
            if (BattleUnit* u = unit(e.unit)) {
                u->hp = std::int16_t(e.hp);
                u->potions = e.potions;
            }
            if (e.unit == turn) acted = true;
            break;
        case Msg::BattleFace:
            if (BattleUnit* u = unit(e.unit)) u->facing = e.facing;
            break;
        default: break;
    }
}

std::optional<Writer> AutoBattler::Think(const BattleMirror& battle, std::uint16_t playerId, float dt) {
    if (!battle.MyTurn(playerId)) {
        lastTurn = {};
        return std::nullopt;
    }
    if (!(lastTurn == battle.turn)) { // our turn just began: a moment to "think"
        lastTurn = battle.turn;
        wait = 0.6f;
    }
    if ((wait -= dt) > 0.0f) return std::nullopt;
    const int self = battle.Self(playerId);
    if (self < 0 || !battle.units[std::size_t(self)].alive) return std::nullopt;
    const rules::Plan plan = rules::Choose(battle.field, battle.units, self, !battle.moved, !battle.acted);
    if (plan.potion) {
        wait = kPotionSeconds + 0.5f;
        return wire::Act(BattleAction::Potion);
    }
    if (plan.moveTile >= 0) {
        const rules::Reach reach = rules::Reachable(battle.field, battle.units, self);
        wait = float(reach.steps[std::size_t(plan.moveTile)]) * kMoveSecondsPerTile + 0.6f;
        return wire::Act(BattleAction::Move, plan.moveTile % BattleField::kSize, plan.moveTile / BattleField::kSize);
    }
    const BattleUnit& me = battle.units[std::size_t(self)];
    if (!battle.acted) { // a class ability, when one fits: a heal when low, a sweep when crowded, else a special blow
        const auto use = [&](int slot, int target) -> std::optional<Writer> {
            if (!SkillUnlocked(me, slot) || me.cool[std::size_t(slot)] || !rules::SkillValid(battle.field, battle.units, self, slot, target)) return std::nullopt;
            wait = kAttackSeconds + 0.8f;
            const BattleUnit& t = battle.units[std::size_t(target)];
            return wire::Act(BattleAction::Skill, slot, 0, {t.side, t.id});
        };
        for (int slot = 0; slot < kSkillSlots; ++slot) {
            const SkillDef& s = ClassSkill(CharacterClass(me.kind), slot);
            if (s.effect == SkillEffect::Heal && me.hp * 10 < me.maxHp * 4)
                if (auto w = use(slot, self)) return w;
            if (s.effect == SkillEffect::Around && rules::SkillAlsoHits(battle.units, self, -1, s).size() >= 2)
                if (auto w = use(slot, self)) return w;
            if (s.aim == SkillAim::Enemy && plan.target >= 0 && plan.moveTile < 0)
                if (auto w = use(slot, plan.target)) return w;
        }
    }
    if (plan.target >= 0) {
        wait = kAttackSeconds + 0.5f;
        const BattleUnit& t = battle.units[std::size_t(plan.target)];
        return wire::Act(BattleAction::Attack, 0, 0, {t.side, t.id});
    }
    wait = 3.0f;
    return wire::Act(BattleAction::EndTurn, kAutoFacing);
}

} // namespace realms
