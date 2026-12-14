// Ember Realms load-test bots: N fake players, each with its own network connection, that join the
// server and wander around the zone (walking and running) exactly like real clients would, and
// fight the battles they wander into (with the same simple fighter the skeletons use).
//
//   RealmsBots [--count 49] [--host 127.0.0.1] [--port 7777] [--seconds 0 (forever)]
//
// Every 5 seconds it prints how many are connected, their snapshot rate, how many players each one
// sees, round-trip time and bandwidth, so you can tell whether the server keeps up.

#include "../shared/Battle.h"
#include "../shared/Crypto.h"
#include "../shared/Secure.h"

#include <enet/enet.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <map>
#include <string>
#include <thread>
#include <vector>

using namespace realms;
using Clock = std::chrono::steady_clock;

namespace {
std::atomic<bool> g_running{true};
void OnSignal(int) { g_running = false; }

struct Rng {
    std::uint32_t s;
    float Float() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return float(s >> 8) / 16777216.0f; }
    std::size_t Index(std::size_t n) { return std::size_t(Float() * float(n)) % n; }
};

struct Bot {
    int index = 0;
    bool bossUp = false;       // a world boss is up, at bossAt
    glm::vec2 bossAt{0.0f};
    ENetHost* host = nullptr;
    ENetPeer* peer = nullptr;
    bool connected = false, welcomed = false;
    std::uint16_t id = 0;
    glm::vec2 pos{0.0f}, target{0.0f};
    std::vector<HexCoord> path; // waypoints still to walk (hexes)
    glm::vec2 lastPos{0.0f};
    float stuck = 0.0f;
    std::uint32_t seq = 0;
    MoveInput recent[3];
    float retarget = 0.0f, pause = 0.0f;
    bool run = false;
    std::uint16_t battle = 0; // in a battle bubble (can't move)
    std::map<std::uint16_t, glm::vec2> bubbles; // every battle going on: id -> centre
    BattleMirror fight;                         // the one we're in
    AutoBattler fighter;
    int won = 0, lost = 0, actions = 0;
    Rng rng;
    float partyClock = 0.0f; // (every fifth bot gathers the next four into a party, and talks to them now and then)
    bool inParty = false;
    int partyChats = 0;
    // the private link, and the road between zones
    secure::KeyPair once;
    secure::Session session;
    ENetAddress address{};
    Realm home = Realm::Valley;
    bool traveller = false, travelling = false; // (--travellers: these head down the road to the other zone, once)
    int hops = 0;
    int debugTick = 0;
    float detour = 0.0f; // (a traveller stepping round something in its way)
    bool shopper = false; // (--shoppers: these go into the shop and buy what they can afford, twice)
    int bought = 0;
    std::uint32_t gold = 0;
    std::size_t bag = 0;
    bool inShop = false;
    std::vector<std::uint8_t> stock;
    crypto::Salt ticket{};
    // stats since the last report
    int snapshots = 0;
    std::uint64_t seen = 0, monsters = 0, bytesIn = 0, bytesOut = 0;
};

void Send(Bot& b, const Writer& w, bool reliable) {
    if (!b.peer) return;
    const auto& d = w.Data();
    const std::vector<std::uint8_t> sealed = b.session.ready ? b.session.Seal(d.data(), d.size()) : d;
    b.bytesOut += sealed.size();
    enet_peer_send(b.peer, reliable ? kReliable : kUnreliable,
                   enet_packet_create(sealed.data(), sealed.size(), reliable ? ENET_PACKET_FLAG_RELIABLE : 0));
}

// The surface zones (each its own server); a bot walks the one it's in.
const Zone& ZoneFor(Realm r) {
    static const Zone valley, dark(1337, Realm::Darkwood), sand(1337, Realm::Sunscar);
    return r == Realm::Darkwood ? dark : r == Realm::Sunscar ? sand : valley;
}

void StartLink(Bot& b) { // connected: our one-time key first (Secure.h)
    b.once = secure::KeyPair::Make();
    b.session = {};
    Writer w(Msg::Secure);
    w.U16(kProtocolVersion);
    for (std::uint8_t x : b.once.pub) w.U8(x);
    Send(b, w, true);
}

// Each bot has its own account ("bot_<name>", password "bot-pass") holding one hero, made the first time.
const char* const kBotNames[] = {"Ash", "Bram", "Cora", "Dain", "Elva", "Finn", "Gwen", "Hale", "Iris", "Jory",
                                 "Kael", "Lyra", "Mira", "Nell", "Orin", "Pip",  "Quin", "Rhea", "Sage", "Tamsin"};
std::string BotName(const Bot& b) { return std::format("{}{}", kBotNames[b.index % 20], b.index / 20 ? std::to_string(b.index / 20) : ""); }
std::string BotAccount(const Bot& b) { return "bot_" + BotName(b); }

void MakeHero(Bot& b) {
    Writer w(Msg::HeroCreate);
    w.Str(BotName(b), kNameMax);
    w.U8(std::uint8_t(b.index % int(CharacterClass::Count)));
    w.U32(std::uint32_t((b.index * 7) & 15) | (b.index % 3 == 0 ? std::uint32_t(look::kMask) : 0u) | (std::uint32_t(b.index % 2) << 8) | (std::uint32_t(b.index % 6) << 16) | (std::uint32_t((b.index * 5) % 13) << 24)); // dressed every which way
    w.U32(std::uint32_t(b.index % 5) | (std::uint32_t((b.index * 3) % 13) << 8) | (std::uint32_t(b.index % 8) << 16) | (std::uint32_t((b.index / 3) % 6) << 24));
    std::uint8_t abilities[6];
    ClassAbilities(CharacterClass(b.index % int(CharacterClass::Count)), abilities);
    for (std::uint8_t v : abilities) w.U8(v);
    MaskArt art = MaskArt::Default(); // (a stripe of colour, a different one each bot)
    for (int x = 0; x < MaskArt::kSize; ++x) art.cell[std::size_t(9 * MaskArt::kSize + x)] = std::uint8_t(2 + b.index % 12);
    std::uint8_t maskBytes[MaskArt::kBytes];
    art.Write(maskBytes);
    for (std::uint8_t v : maskBytes) w.U8(v);
    Send(b, w, true);
}

void ReceiveOpen(Bot& b, const Zone& zone, const std::uint8_t* data, std::size_t size);

void Receive(Bot& b, const std::uint8_t* data, std::size_t size) {
    b.bytesIn += size;
    if (b.session.ready) {
        std::vector<std::uint8_t> plain;
        if (b.session.Open(data, size, plain)) ReceiveOpen(b, ZoneFor(b.home), plain.data(), plain.size());
        else std::printf("bot %d: a packet that didn't open\n", b.index);
        return;
    }
    Reader r(data, size);
    const auto type = Msg(r.U8());
    if (type == Msg::Reject) {
        std::printf("bot %d rejected: %s\n", b.index, r.Str().c_str());
        return;
    }
    if (type != Msg::SecureOk) return;
    secure::Key pub{}, once{};
    std::uint8_t check[16];
    for (std::uint8_t& x : pub) x = r.U8();
    for (std::uint8_t& x : once) x = r.U8();
    for (std::uint8_t& x : check) x = r.U8();
    bool ok = false;
    const secure::Session session = secure::Session::Client(b.once, pub, once, check, ok);
    if (!r.Ok() || !ok) {
        std::printf("bot %d: the server failed its check\n", b.index);
        return;
    }
    b.session = session;
    if (b.travelling) {
        Writer w(Msg::Arrive);
        for (std::uint8_t x : b.ticket) w.U8(x);
        Send(b, w, true);
    } else {
        Writer hello(Msg::Hello);
        hello.U16(kProtocolVersion);
        hello.Str(BotAccount(b), kNameMax);
        Send(b, hello, true);
    }
}

void ReceiveOpen(Bot& b, const Zone& zone, const std::uint8_t* data, std::size_t size) {
    Reader r(data, size);
    const auto type = Msg(r.U8());
    if (type == Msg::Travel) { // over to the other zone's server
        const auto realm = Realm(r.U8());
        const std::string host = r.Str();
        const std::uint16_t port = r.U16();
        for (std::uint8_t& x : b.ticket) x = r.U8();
        if (!r.Ok()) return;
        if (!host.empty()) enet_address_set_host(&b.address, host.c_str());
        b.address.port = port;
        enet_peer_disconnect_now(b.peer, 0);
        b.peer = enet_host_connect(b.host, &b.address, kChannelCount, 0);
        b.connected = b.welcomed = false;
        b.travelling = true;
        b.session = {};
        b.fight = {};
        b.battle = 0;
        b.bubbles.clear();
        b.path.clear();
        ++b.hops;
        std::printf("bot %s: off to %s\n", BotName(b).c_str(), RealmName(realm));
        return;
    }
    if (type == Msg::Inventory) {
        const std::uint32_t gold = r.U32();
        for (int i = 0; i < int(ItemSlot::Count); ++i) r.U8(); // (what's worn)
        const std::size_t n = r.U8();
        if (r.Ok()) {
            if (b.shopper && b.inShop && n > b.bag) std::printf("bot %s: bought something (%u gold left, %zu in the bag)\n", BotName(b).c_str(), gold, n);
            b.gold = gold, b.bag = n;
        }
        return;
    }
    if (type == Msg::Where) {
        b.inShop = r.U8() == std::uint8_t(Place::Shop);
        if (b.inShop) std::printf("bot %s: in the shop with %u gold\n", BotName(b).c_str(), b.gold);
        return;
    }
    if (type == Msg::WorldBoss) { // half the bots answer the call
        const int phase = r.U8();
        const float x = r.F32(), z = r.F32();
        b.bossUp = phase == 2;
        b.bossAt = {x, z};
        return;
    }
    if (type == Msg::Shop) {
        r.U32();
        const int n = r.U8();
        b.stock.clear();
        for (int i = 0; i < n; ++i) b.stock.push_back(r.U8());
        return;
    }
    if (type == Msg::Notice) {
        std::printf("bot %s: %s\n", BotName(b).c_str(), r.Str().c_str());
        return;
    }
    if (type == Msg::Challenge) {
        const bool known = r.U8() != 0;
        crypto::Salt salt{}, nonce{};
        for (std::uint8_t& x : salt) x = r.U8();
        for (std::uint8_t& x : nonce) x = r.U8();
        const crypto::Digest key = crypto::AccountKey("bot-pass", salt, BotAccount(b));
        const crypto::Digest send = known ? crypto::Proof(key, nonce) : key;
        Writer w(Msg::Login);
        w.U8(known ? 0 : 1);
        for (std::uint8_t x : send) w.U8(x);
        Send(b, w, true);
    } else if (type == Msg::Heroes) {
        r.Str();
        r.U8();
        const int n = r.U8();
        int mine = -1;
        for (int i = 0; i < n; ++i) {
            const std::string name = r.Str();
            for (int k = 0; k < 2 + 8 + MaskArt::kBytes + 5; ++k) r.U8(); // class, level, look, mask, gear, needsLook
            if (name == BotName(b)) mine = i;
        }
        if (mine < 0) return MakeHero(b);
        Writer w(Msg::HeroPlay);
        w.U8(std::uint8_t(mine));
        Send(b, w, true);
    } else if (type == Msg::PartyInvite) { // always glad of company
        Writer w(Msg::PartyAct);
        w.U8(std::uint8_t(PartyAction::Accept));
        w.Str("");
        Send(b, w, true);
    } else if (type == Msg::Party) {
        r.U16();
        b.inParty = r.U8() > 1;
    } else if (type == Msg::Reject) {
        std::printf("bot %s: %s\n", BotName(b).c_str(), r.Str().c_str());
    } else if (type == Msg::Welcome) {
        b.id = r.U16();
        r.U32();
        b.pos.x = r.F32();
        b.pos.y = r.F32();
        b.home = Realm(r.U8());
        b.target = b.pos;
        b.welcomed = true;
        if (b.travelling) std::printf("bot %s: arrived in %s\n", BotName(b).c_str(), RealmName(b.home));
        b.travelling = false;
    } else if (type == Msg::Snapshot) {
        r.U32();
        r.U32();
        b.pos.x = r.F32();
        b.pos.y = r.F32();
        b.battle = r.U16();
        const int players = r.U16();
        for (int i = 0; i < players; ++i) r.U16(), r.Pos(), r.Pos(), r.U8(), r.U8();
        const int monsters = r.U16();
        if (!r.Ok()) return;
        b.seen += std::uint64_t(players);
        b.monsters += std::uint64_t(monsters);
        ++b.snapshots;
    } else if (type == Msg::BattleStart) {
        const std::uint16_t id = r.U16();
        const float x = r.F32(), z = r.F32();
        if (r.Ok()) b.bubbles[id] = {x, z};
    } else if (type == Msg::BattleEnd) {
        const std::uint16_t id = r.U16();
        const auto result = BattleResult(r.U8());
        b.bubbles.erase(id);
        if (id == b.fight.id) {
            (result == BattleResult::Won ? b.won : b.lost)++;
            b.fight = {};
            if (result == BattleResult::Lost) { // carried back to the inn: sleep it off
                const std::pair<WorldAction, int> steps[] = {{WorldAction::Enter, int(Place::Inn)}, {WorldAction::Rest, 0}, {WorldAction::Leave, 0}};
                for (const auto& [action, arg] : steps) {
                    Writer w(Msg::WorldAct);
                    w.U8(std::uint8_t(action));
                    w.U16(std::uint16_t(arg));
                    Send(b, w, true);
                }
            }
        }
    } else if (BattleEvent e; ParseBattleEvent(type, r, e)) {
        if (type == Msg::BattleState && e.battle != b.fight.id) { // we're in a new battle
            b.fight = {};
            b.fight.id = e.battle;
            b.fight.field = BattleField::Make(zone, b.bubbles[e.battle], e.battle);
        }
        b.fight.Apply(e);
    } else if (type == Msg::Reject) {
        std::printf("bot %d rejected: %s\n", b.index, r.Str().c_str());
    }
}

void Think(Bot& b, const Zone& zone, int count) {
    b.partyClock += kTickDt;
    if (b.index % kPartyMax == 0 && b.partyClock > 3.0f && b.partyClock - kTickDt <= 3.0f) // a few seconds in: gather the party
        for (int k = 1; k < kPartyMax && b.index + k < count; ++k) {
            Bot other;
            other.index = b.index + k;
            Writer w(Msg::PartyAct);
            w.U8(std::uint8_t(PartyAction::Invite));
            w.Str(BotName(other), kNameMax);
            Send(b, w, true);
        }
    if (b.inParty && b.partyClock > 20.0f * float(b.partyChats + 1) + float(b.index % 7)) { // a word to the party
        ++b.partyChats;
        Writer w(Msg::Chat);
        w.U8(std::uint8_t(ChatChannel::Party));
        w.Str("");
        w.Str(std::format("{} here, all well.", BotName(b)), kChatMax);
        Send(b, w, true);
    }
    if (b.fight.id) // in a battle: take our turns
        if (auto act = b.fighter.Think(b.fight, b.id, kTickDt)) {
            Send(b, *act, true);
            ++b.actions;
        }
    // Wander: pick a walkable hex anywhere in the zone, follow the hex path there (walking or
    // running), sometimes pause, pick another. If something blocks the way for a while, give up.
    if (b.shopper && !b.battle && b.bought < 2) { // into the shop: buy the cheapest thing we can afford
        if (b.inShop) {
            b.pause -= kTickDt;
            if (b.pause <= 0.0f && !b.stock.empty()) {
                int pick = -1, best = 1 << 30;
                for (std::uint8_t id : b.stock)
                    if (const int price = BuyPrice(ShopPrice(id), 0); price < best) best = price, pick = id;
                Writer w(Msg::WorldAct);
                w.U8(std::uint8_t(WorldAction::Buy));
                w.U16(std::uint16_t(pick));
                Send(b, w, true);
                b.pause = 1.0f;
                if (++b.bought == 2) {
                    Writer out(Msg::WorldAct);
                    out.U8(std::uint8_t(WorldAction::Leave));
                    out.U16(0);
                    Send(b, out, true);
                }
            }
            return;
        }
        const glm::vec2 door = zone.Door(Place::Shop);
        if (glm::distance(b.pos, door) < kDoorRange - 0.5f) {
            if (b.pause <= 0.0f) {
                Writer w(Msg::WorldAct);
                w.U8(std::uint8_t(WorldAction::Enter));
                w.U16(std::uint16_t(Place::Shop));
                Send(b, w, true);
                b.pause = 2.0f;
            }
        } else if (b.path.empty() || b.stuck > 1.5f) {
            b.path = zone.FindPath(zone.HexAt(b.pos), zone.HexAt(door));
            b.retarget = 1e9f, b.run = false, b.stuck = 0.0f, b.pause = 0.0f;
        }
    }
    if (b.detour > 0.0f) b.detour -= kTickDt;
    if (b.traveller && b.hops < 2 && !b.battle && b.detour <= 0.0f) { // down the road to the next zone (the valley, the Darkwood, then the Sunscar)
        const glm::vec2 gate = zone.Ways().back().pos;
        if (glm::distance(b.pos, gate) < kGateRange) {
            if (b.pause <= 0.0f) {
                Writer w(Msg::WorldAct);
                w.U8(std::uint8_t(WorldAction::Travel));
                w.U16(0);
                Send(b, w, true);
                b.pause = 2.0f;
            }
        } else if (b.stuck > 1.5f) { // walked into something: step aside to a nearby spot for a moment, then on again
            const HexCoord here = zone.HexAt(b.pos);
            const HexCoord aside{here.c + int(b.rng.Index(5)) - 2, here.r + int(b.rng.Index(5)) - 2};
            b.path = zone.FindPath(here, aside);
            b.detour = 2.5f, b.stuck = 0.0f, b.pause = 0.0f;
        } else if (b.path.empty() || zone.HexCenter(b.path.back()) != zone.HexCenter(zone.HexAt(gate))) {
            b.path = zone.FindPath(zone.HexAt(b.pos), zone.HexAt(gate));
            if (std::getenv("BOT_DEBUG")) std::printf("bot %s: to the gate (%.0f,%.0f) from (%.0f,%.0f): %zu hexes\n", BotName(b).c_str(), gate.x, gate.y, b.pos.x, b.pos.y, b.path.size());
            b.retarget = 1e9f, b.run = true, b.stuck = 0.0f, b.pause = 0.0f;
        }
    }
    if (std::getenv("BOT_DEBUG") && (b.debugTick++ % 100) == 0) std::printf("bot %s at (%.0f,%.0f) path %zu stuck %.1f pause %.1f battle %d\n", BotName(b).c_str(), b.pos.x, b.pos.y, b.path.size(), b.stuck, b.pause, int(b.battle));
    b.retarget -= kTickDt;
    const float moved = glm::distance(b.pos, b.lastPos);
    b.lastPos = b.pos;
    b.stuck = (b.pause <= 0.0f && moved < 0.02f && !b.battle) ? b.stuck + kTickDt : 0.0f;
    while (!b.path.empty() && glm::distance(b.pos, zone.WalkPoint(b.path.front())) < 1.6f) b.path.erase(b.path.begin());
    if (b.pause > 0.0f) {
        b.pause -= kTickDt;
    } else if (b.path.empty() || b.retarget <= 0.0f || b.stuck > 1.5f) {
        const auto& hexes = zone.WalkableHexes();
        if (!hexes.empty()) {
            // Half the time somewhere nearby, half the time anywhere: bots spread over the whole zone.
            const HexCoord here = zone.HexAt(b.pos);
            HexCoord dest = hexes[b.rng.Index(hexes.size())];
            if (b.rng.Float() < 0.5f)
                for (int i = 0; i < 8; ++i) {
                    const HexCoord h = hexes[b.rng.Index(hexes.size())];
                    if (glm::distance(zone.HexCenter(h), b.pos) < 50.0f) { dest = h; break; }
                }
            if (b.bossUp && b.index % 2 == 0 && b.rng.Float() < 0.8f) dest = zone.HexAt(b.bossAt); // (to the world boss)
            b.path = zone.FindPath(zone.Walkable(here) ? here : dest, dest);
            if (b.stuck > 1.5f && !b.path.empty()) b.path.erase(b.path.begin()); // step to a neighbour first
        }
        b.run = b.rng.Float() < 0.35f;
        b.retarget = 40.0f;
        b.stuck = 0.0f;
        if (b.rng.Float() < 0.3f) b.pause = 1.0f + b.rng.Float() * 3.0f;
    }
    b.target = b.path.empty() ? b.pos : zone.WalkPoint(b.path.front());
    MoveInput in;
    in.seq = ++b.seq;
    if (b.pause <= 0.0f && !b.path.empty()) {
        glm::vec2 d = b.target - b.pos;
        if (glm::length(d) > 0.01f) d = glm::normalize(d);
        in.dx = std::int8_t(std::lround(d.x * 127.0f));
        in.dz = std::int8_t(std::lround(d.y * 127.0f));
        in.flags = b.run ? kRun : 0;
    }
    b.recent[2] = b.recent[1];
    b.recent[1] = b.recent[0];
    b.recent[0] = in;
    Writer w(Msg::Input);
    const int n = std::min<int>(3, int(b.seq));
    w.U8(std::uint8_t(n));
    for (int i = 0; i < n; ++i) {
        w.U32(b.recent[i].seq);
        w.I8(b.recent[i].dx);
        w.I8(b.recent[i].dz);
        w.U8(b.recent[i].flags);
    }
    Send(b, w, false);
}

} // namespace

int main(int argc, char** argv) {
    int count = 49;
    std::string hostName = "127.0.0.1";
    std::uint16_t port = kDefaultPort;
    double seconds = 0;
    int travellers = 0, shoppers = 0;
    for (int i = 1; i < argc; ++i) {
        if (i + 1 < argc && std::strcmp(argv[i], "--travellers") == 0) travellers = std::atoi(argv[++i]);
        else if (i + 1 < argc && std::strcmp(argv[i], "--shoppers") == 0) shoppers = std::atoi(argv[++i]);
        if (i + 1 < argc && std::strcmp(argv[i], "--count") == 0) count = std::atoi(argv[++i]);
        else if (i + 1 < argc && std::strcmp(argv[i], "--host") == 0) hostName = argv[++i];
        else if (i + 1 < argc && std::strcmp(argv[i], "--port") == 0) port = std::uint16_t(std::atoi(argv[++i]));
        else if (i + 1 < argc && std::strcmp(argv[i], "--seconds") == 0) seconds = std::atof(argv[++i]);
    }
    if (enet_initialize() != 0) return 1;
    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);

    ENetAddress address{};
    enet_address_set_host(&address, hostName.c_str());
    address.port = port;
    std::vector<Bot> bots(std::size_t(std::max(count, 0)));
    for (int i = 0; i < count; ++i) {
        Bot& b = bots[std::size_t(i)];
        b.index = i;
        b.rng.s = 0x1234567u + std::uint32_t(i) * 7919u;
        b.traveller = i < travellers;
        b.shopper = i >= count - shoppers; // (the last ones)
        b.address = address;
        b.host = enet_host_create(nullptr, 1, kChannelCount, 0, 0);
        b.peer = b.host ? enet_host_connect(b.host, &address, kChannelCount, 0) : nullptr;
        if (!b.peer) std::printf("bot %d: could not create a connection\n", i);
    }
    std::printf("Connecting %d bots to %s:%u\n", count, hostName.c_str(), port);

    const auto start = Clock::now();
    auto next = Clock::now(), lastReport = Clock::now();
    while (g_running) {
        for (Bot& b : bots) {
            if (!b.host) continue;
            ENetEvent ev;
            while (enet_host_service(b.host, &ev, 0) > 0) {
                if (ev.type == ENET_EVENT_TYPE_CONNECT) {
                    b.connected = true;
                    StartLink(b);
                } else if (ev.type == ENET_EVENT_TYPE_RECEIVE) {
                    Receive(b, ev.packet->data, ev.packet->dataLength);
                    enet_packet_destroy(ev.packet);
                } else if (ev.type == ENET_EVENT_TYPE_DISCONNECT) {
                    b.connected = b.welcomed = false;
                }
            }
        }
        if (Clock::now() >= next) {
            next += std::chrono::microseconds(1000000 / kTickRate);
            for (Bot& b : bots)
                if (b.welcomed) Think(b, ZoneFor(b.home), count);
            for (Bot& b : bots)
                if (b.host) enet_host_flush(b.host);
        }
        const double since = std::chrono::duration<double>(Clock::now() - lastReport).count();
        if (since >= 5.0) {
            int joined = 0, snaps = 0, fighting = 0, won = 0, lost = 0, actions = 0;
            std::uint64_t seen = 0, monsters = 0, in = 0, out = 0, rtt = 0;
            for (Bot& b : bots) {
                if (!b.welcomed) continue;
                ++joined;
                snaps += b.snapshots;
                seen += b.seen;
                monsters += b.monsters;
                fighting += b.battle != 0;
                won += b.won, lost += b.lost, actions += b.actions;
                in += b.bytesIn;
                out += b.bytesOut;
                rtt += b.peer->roundTripTime;
                b.snapshots = 0;
                b.seen = b.monsters = b.bytesIn = b.bytesOut = 0;
            }
            const double per = joined ? double(joined) : 1.0;
            std::printf("[bots] %d/%d in the realm | %.1f snapshots/s each | sees %.1f players | rtt %.0f ms | per bot: in %.1f KB/s, out %.2f KB/s\n",
                        joined, count, snaps / per / since, snaps ? double(seen) / snaps : 0.0, double(rtt) / per,
                        double(in) / per / since / 1024.0, double(out) / per / since / 1024.0);
            std::map<std::string, int> regions;
            for (const Bot& b : bots)
                if (b.welcomed) ++regions[RegionName(ZoneFor(b.home).RegionAt(b.pos), b.home)];
            std::string where;
            for (const auto& [name, n] : regions) where += std::format("{}{} {}", where.empty() ? "" : ", ", name, n);
            std::printf("[bots] where: %s\n", where.c_str());
            std::printf("[bots] %d in battles right now | each sees %.1f monsters | so far: %d wins, %d losses (bot-battles), %d battle actions\n",
                        fighting, snaps ? double(monsters) / snaps : 0.0, won, lost, actions);
            std::fflush(stdout);
            lastReport = Clock::now();
        }
        if (seconds > 0 && std::chrono::duration<double>(Clock::now() - start).count() > seconds) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    for (Bot& b : bots)
        if (b.peer) enet_peer_disconnect_now(b.peer, 0);
    for (Bot& b : bots)
        if (b.host) enet_host_destroy(b.host);
    enet_deinitialize();
    return 0;
}
