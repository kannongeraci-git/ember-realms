// Ember Realms zone server: the one authority over the world.
//
//   RealmsServer [--port 7777] [--max 50] [--stats 10]
//
// Clients send inputs (30 a second); the server moves everyone with the same code the clients use to
// predict, and sends each client a snapshot of the players and monsters near it 15 times a second.
// Groups of skeletons roam the wilds; touching one (or being caught by one) opens a battle bubble
// that holds everyone inside it for a turn-based tactics battle (rules in shared/Battle.h; the server
// decides every move and blow), and any player who walks into a bubble joins that battle.
// No graphics: it runs in a console on Windows or Linux.

#include "../shared/Battle.h"
#include "../shared/Crypto.h"
#include "../shared/Secure.h"
#include "Store.h"

#include <enet/enet.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <format>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sstream>
#include <map>
#include <memory>
#include <thread>

using namespace realms;
using Clock = std::chrono::steady_clock;

namespace {
std::atomic<bool> g_running{true};
void OnSignal(int) { g_running = false; }

// Admin commands typed into the server's window (or its console): read on their own thread, run between ticks.
std::mutex g_consoleMutex;
std::deque<std::string> g_console;
void ConsoleLines() {
    std::string line;
    while (g_running && std::getline(std::cin, line)) {
        const std::lock_guard lock(g_consoleMutex);
        g_console.push_back(line);
    }
}

// Settings from realms_server.cfg ("key = value" lines; # starts a comment). The command line wins over the file.
// Where a neighbouring zone's server is, as players should reach it ("" host: the address they used for this one).
struct Link {
    std::string host;
    std::uint16_t port = 0; // 0: that zone's usual port (ZonePort)
};

struct Config {
    Realm zone = Realm::Valley;
    std::uint16_t port = 0;            // 0: 7777 for the valley, 7778 for the Darkwood, 7779 for the Sunscar
    int maxPlayers = 200;
    std::array<Link, std::size_t(Realm::Count)> links{}; // by zone
    double stats = 10.0;               // seconds between status lines (0: none)
    double backupHours = -1.0;         // a copy of realms.db into backups/ this often (-1: 6 hours on the valley, never on the Darkwood)
    int backupKeep = 14;               // how many copies to keep
    double bossHours = 3.0;            // a world boss rises about this often (0: never, but by the "boss" command)
    std::uint16_t legacyPort = 0;      // (link = host:port, from before the third zone)

    bool Set(const std::string& key, const std::string& value) {
        if (key == "zone") {
            const auto z = ZoneFromKey(value);
            if (!z) std::fprintf(stderr, "unknown zone \"%s\" (valley, darkwood or sunscar)\n", value.c_str());
            zone = z.value_or(Realm::Valley);
        }
        else if (key == "port") port = std::uint16_t(std::atoi(value.c_str()));
        else if (key == "max" || key == "max_players") maxPlayers = std::atoi(value.c_str());
        else if (key == "link" || key.rfind("link_", 0) == 0) { // link = host (every other zone), link_<zone> = host[:port]
            std::string link = value;
            std::uint16_t linkPort = 0;
            if (const auto colon = link.rfind(':'); colon != std::string::npos) linkPort = std::uint16_t(std::atoi(link.c_str() + colon + 1)), link.resize(colon);
            if (link == "-") link.clear();
            if (key == "link") {
                for (Link& l : links) l.host = link;
                if (linkPort) legacyPort = linkPort; // (older settings: "host:port" of the one other zone)
            } else if (const auto z = ZoneFromKey(key.substr(5))) {
                links[std::size_t(*z)] = {link, linkPort};
            } else {
                return false;
            }
        } else if (key == "boss_hours") {
            bossHours = std::atof(value.c_str());
        } else if (key == "stats") stats = std::atof(value.c_str());
        else if (key == "backup_hours") backupHours = std::atof(value.c_str());
        else if (key == "backup_keep") backupKeep = std::max(1, std::atoi(value.c_str()));
        else return false;
        return true;
    }
    void Load(const std::string& path) {
        std::ifstream in(path);
        std::string line;
        while (std::getline(in, line)) {
            if (const auto hash = line.find('#'); hash != std::string::npos) line.resize(hash);
            const auto eq = line.find('=');
            if (eq == std::string::npos) continue;
            const auto trim = [](std::string t) {
                while (!t.empty() && std::isspace(static_cast<unsigned char>(t.back()))) t.pop_back();
                while (!t.empty() && std::isspace(static_cast<unsigned char>(t.front()))) t.erase(t.begin());
                return t;
            };
            const std::string key = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));
            if (!Set(key, value)) std::fprintf(stderr, "%s: unknown setting \"%s\"\n", path.c_str(), key.c_str());
        }
    }
};

void Log(const std::string& text) {
    const auto t = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
    std::printf("[%10.3f] %s\n", t, text.c_str());
    std::fflush(stdout);
}

std::uint8_t PackYaw(float yaw) { return std::uint8_t(int(std::round(yaw / 6.2831853f * 256.0f)) & 0xFF); }
std::uint8_t PackSpeed(float speed) { return std::uint8_t(std::clamp(speed * 20.0f, 0.0f, 255.0f)); }

struct Rng { // xorshift32
    std::uint32_t s;
    float Float() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return float(s >> 8) / 16777216.0f; }
    int Int(int n) { return int(Float() * float(n)) % n; }
};

struct Player {
    ENetPeer* peer = nullptr;
    // the account (Hello -> Challenge -> Login), and the hero being played
    secure::Session session; // the encrypted link (everything after the handshake: Secure.h)
    enum class Login : std::uint8_t { None, Challenged, In } login = Login::None;
    std::string account;
    std::int64_t accountId = 0, heroId = 0;
    bool accountKnown = false;
    crypto::Salt salt{}, nonce{};
    std::vector<HeroRow> heroes; // this account's, as last sent
    std::uint16_t id = 0;
    bool joined = false; // in the realm as one of their heroes
    std::string name;
    CharacterClass cls = CharacterClass::Knight;
    MoveState state;
    std::deque<MoveInput> queue;
    std::uint32_t newestSeq = 0, ackSeq = 0;
    std::uint16_t battle = 0; // the bubble this player is in (0 = none)
    Progress progress;        // level, experience, stat points
    Gear gear;                // gold, what they wear, their bag
    int hp = -1;              // health carries over between battles (-1: not set yet = full)
    std::uint8_t potions = kPotionsStart;
    Look look = 0;            // how they look (see Shared.h)
    std::array<std::uint8_t, MaskArt::kBytes> mask{}; // their mask, as sent (shown when the look says they wear it)
    Place inside = Place::World; // in the inn or the smith's (their own little areas)
    Realm realm = Realm::Valley; // which map they are on
    bool chestKey = false;       // helped fell the crypt's boss: may open its chest once
    struct QuestHeld { QuestState state = QuestState::Open; std::uint16_t count = 0; };
    std::vector<QuestHeld> quests = std::vector<QuestHeld>(std::size_t(QuestCount())); // by quest id
    float fullNotice = 0.0f;  // seconds until we may tell them again that a battle is full
    float safe = 0.0f;        // seconds of protection left after a battle
    std::uint16_t party = 0;  // the party they're in (0 = none)
    std::uint16_t invitedTo = 0, invitedBy = 0; // an open invitation: the inviter's party (0 = they had none yet) and the inviter
    float inviteLeft = 0.0f;
    std::uint16_t lastWhisper = 0; // (who to answer with /r: the client remembers the name)
};

struct Party {
    std::uint16_t id = 0, leader = 0;
    std::vector<std::uint16_t> members; // player ids, the leader among them
};

struct Monster {
    std::uint16_t id = 0;
    MonsterKind kind = MonsterKind::Warrior;
    glm::vec2 pos{0.0f}, offset{0.0f}; // offset: its place in the group's formation
    float yaw = 0.0f, speed = 0.0f;
    bool elite = false; // the band's champion
    bool boss = false;  // the crypt's boss
    bool giant = false; // the zone's world boss
};

struct Group {
    int index = 0;
    glm::vec2 home{0.0f}, centre{0.0f}, target{0.0f};
    std::vector<Monster> members;
    bool alive = false;
    int level = 1; // by distance from town
    Realm realm = Realm::Valley;
    bool boss = false; // the band in the crypt's last hall
    bool world = false; // the world boss and its retinue (risen now and then, never respawned on its own)
    float respawn = 0.0f, pause = 0.0f, retarget = 0.0f;
    std::uint16_t battle = 0;
    std::uint16_t chasing = 0; // player id
};

struct Battle {
    std::uint16_t id = 0;
    glm::vec2 centre{0.0f};
    BattleField field;        // the tactics arena it raised
    glm::vec2 heroSide{0.0f}; // where the heroes line up
    int group = -1;
    Realm realm = Realm::Valley;
    std::vector<std::uint16_t> players;
    std::vector<BattleUnit> units;
    UnitKey turn;
    int cap = kBattleMaxPlayers; // heroes it takes (a world boss's: more)
    bool hasTurn = false, moved = false, acted = false;
    float turnLeft = 0.0f; // a player's turn passes when this runs out
    float busy = 0.0f;     // seconds until the screens have finished showing the last action
    int turns = 0;
    // What is still to play out, one piece at a time: a walk broken up by the opportunity attacks it
    // provokes, and an escape after the blows aimed at the one leaving.
    struct Step {
        enum Kind : std::uint8_t { Walk, Swing, Flee } kind;
        UnitKey unit;           // who walks / is struck / flees
        std::vector<int> path;  // Walk: the tiles
        UnitKey attacker;       // Swing: who strikes
    };
    std::deque<Step> script;
};

class Server {
public:
    Server(std::uint16_t port, int maxPlayers, Realm home, const std::array<Link, std::size_t(Realm::Count)>& links, double backupHours, int backupKeep)
        : m_max(std::min(maxPlayers, kMaxPlayers)), m_home(home), m_links(links), m_backupHours(backupHours), m_backupKeep(backupKeep) {
        for (std::size_t z = 0; z < m_links.size(); ++z)
            if (!m_links[z].port) m_links[z].port = ZonePort(Realm(z));
        if (m_home != Realm::Valley) m_zone = Zone(1337, m_home), m_under = Zone(1337, Below(m_home));
        m_key = LoadOrMakeKey();
        ENetAddress address{};
        address.host = ENET_HOST_ANY;
        address.port = port;
        m_host = enet_host_create(&address, std::size_t(m_max + 8), kChannelCount, 0, 0);
        if (!m_host) throw std::runtime_error(std::format("could not listen on UDP port {} (already in use?)", port));
        ImportOldSaves();
        ApplyGrants();
        Log(std::format("{} accounts, {} heroes in {}", m_store.CountAccounts(), m_store.CountHeroes(), kDatabase));
        m_nodeTimer.assign(m_zone.Nodes().size(), 0.0f);
        m_lootRng.s = std::uint32_t(std::chrono::system_clock::now().time_since_epoch().count()) | 1u; // different drops every run
        PlaceCamps();
        int kinds[int(MonsterKind::Count)] = {};
        for (const Group& g : m_groups)
            for (const Monster& m : g.members) ++kinds[std::min<int>(int(m.kind), int(MonsterKind::Count) - 1)];
        std::string beasts;
        for (int k = kSkeletonKinds; k < int(MonsterKind::Count); ++k)
            if (kinds[k]) beasts += std::format(", {} {}", kinds[k], kinds[k] == 1 ? std::string(MonsterName(MonsterKind(k))) : MonsterKind(k) == MonsterKind::Mummy ? std::string("Mummies") : MonsterKind(k) == MonsterKind::Wolf ? std::string("Grey Wolves") : std::string(MonsterName(MonsterKind(k))) + "s");
        Log(std::format("Ember Realms server for {} listening on UDP port {} (up to {} players), {} monster camps{}",
                        RealmName(m_home), port, m_max, m_groups.size(), beasts));
        for (const Zone::Way& way : m_zone.Ways()) {
            const Link& l = m_links[std::size_t(way.to)];
            Log(std::format("The road to {} leads to {}:{}", RealmName(way.to), l.host.empty() ? "the same address" : l.host, l.port));
        }
        Log(std::format("This server's key is {} (players' games remember it)", secure::Fingerprint(m_key.pub)));
    }
    ~Server() {
        if (m_host) enet_host_destroy(m_host);
    }

    void Run(double statsEvery) {
        auto next = Clock::now();
        auto lastStats = Clock::now();
        while (g_running) {
            // Handle network traffic until the next tick is due.
            const auto now = Clock::now();
            const auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(next - now).count();
            ENetEvent ev;
            if (enet_host_service(m_host, &ev, wait > 0 ? enet_uint32(wait) : 0) > 0) {
                do { Handle(ev); } while (enet_host_check_events(m_host, &ev) > 0);
                continue;
            }
            if (Clock::now() < next) continue;
            next += std::chrono::microseconds(1000000 / kTickRate);
            if (Clock::now() - next > std::chrono::seconds(1)) next = Clock::now(); // fell far behind: don't spiral

            const auto t0 = Clock::now();
            Tick();
            m_tickSeconds += std::chrono::duration<double>(Clock::now() - t0).count();
            RunConsole();
            Restock();
            if (const bool night = Night(); night != m_wasNight) { // night falls, day breaks: everyone hears
                if (m_ticksRun > 0) ServerChat(night ? "Night falls. The dead grow bolder - and richer." : "Dawn breaks over the realm.");
                m_wasNight = night;
            }
            ++m_ticksRun;
            if (m_backupHours > 0 && Clock::now() - m_lastBackup > std::chrono::duration<double, std::ratio<3600>>(m_backupHours)) Backup();
            ++m_ticksSinceStats;

            if (statsEvery > 0 && Clock::now() - lastStats > std::chrono::duration<double>(statsEvery)) {
                const double secs = std::chrono::duration<double>(Clock::now() - lastStats).count();
                lastStats = Clock::now();
                int alive = 0, fighting = 0;
                for (const Group& g : m_groups) alive += g.alive, fighting += g.battle != 0;
                Log(std::format("{} players | tick {:.3f} ms avg | out {:.1f} KB/s, in {:.1f} KB/s | {:.0f} ticks/s | "
                                "monster groups {}/{} roaming, {} battles ({} started, {} won, {} lost) | "
                                "loot from {} skeletons: gold {}, common {}, uncommon {}, ember {} | gathered {}, crafted {} | swings {}, missed {}, crits {}, opportunity {}, abilities {}, heroes fallen {}",
                                Joined(), 1000.0 * m_tickSeconds / std::max(1, m_ticksSinceStats), m_bytesOut / 1024.0 / secs,
                                m_bytesIn / 1024.0 / secs, m_ticksSinceStats / secs, alive - fighting, m_groups.size(),
                                m_battles.size(), m_battlesStarted, m_battlesWon, m_battlesLost, m_felled, m_goldDrops, m_commonDrops, m_uncommonDrops, m_emberDrops, m_gathered, m_crafted, m_swings, m_misses, m_crits, m_opportunity, m_skills, m_heroDeaths));
                m_bytesOut = m_bytesIn = 0;
                m_tickSeconds = 0;
                m_ticksSinceStats = 0;
            }
        }
        Log("Shutting down");
        for (auto& [peer, p] : m_players)
            if (p->joined) LeaveRealm(*p); // (saves them)
        for (auto& [peer, p] : m_players) enet_peer_disconnect(peer, 0);
        enet_host_flush(m_host);
    }

private:
    // --- admin: commands typed into the server, and backups ---
    void RunConsole() {
        std::deque<std::string> lines;
        {
            const std::lock_guard lock(g_consoleMutex);
            lines.swap(g_console);
        }
        for (const std::string& line : lines) {
            std::istringstream in(line);
            std::string cmd;
            in >> cmd;
            std::string rest;
            std::getline(in >> std::ws, rest);
            for (char& c : cmd) c = char(std::tolower(static_cast<unsigned char>(c)));
            if (cmd.empty()) continue;
            if (cmd == "help" || cmd == "?") {
                Log("Commands: players | say <message> | kick <hero> [reason] | gold <hero> <amount> | boss [now] | save | backup | shutdown");
            } else if (cmd == "boss") { // a world boss: warned of a minute ahead (or "boss now")
                if (m_wb.phase == 2) Log(std::format("{} is already up ({} / {} health)", WorldBossName(m_home), m_wb.hp, m_wb.maxHp));
                else if (rest == "now") RiseWorldBoss();
                else WarnWorldBoss(60);
            } else if (cmd == "players" || cmd == "who") {
                std::string list;
                for (const auto& [peer, p] : m_players)
                    if (p->joined) list += std::format("{}{} (level {} {}, account {}, {})", list.empty() ? "" : ", ", p->name, p->progress.level, ClassName(p->cls), p->account, PeerAddress(p->peer));
                Log(std::format("{} players in {}{}{}", Joined(), RealmName(m_home), list.empty() ? "" : ": ", list));
            } else if (cmd == "say" && !rest.empty()) {
                ServerChat("[Server] " + rest);
                Log("Said: " + rest);
            } else if (cmd == "kick" && !rest.empty()) {
                std::istringstream words(rest);
                std::string who, why;
                words >> who;
                std::getline(words >> std::ws, why);
                Player* target = nullptr;
                for (auto& [peer, p] : m_players)
                    if (p->joined && SameName(p->name, who)) target = p.get();
                if (!target) {
                    Log("No hero called " + who + " here.");
                    continue;
                }
                Log("Kicked " + target->name);
                LeaveRealm(*target);
                Reject(*target, why.empty() ? std::string("You were removed from the realm by its keeper.") : why);
            } else if (cmd == "gold" && !rest.empty()) { // a gift (or a fine, negative) of gold
                std::istringstream words(rest);
                std::string who;
                long long amount = 0;
                words >> who >> amount;
                Player* target = nullptr;
                for (auto& [peer, p] : m_players)
                    if (p->joined && SameName(p->name, who)) target = p.get();
                if (!target || !amount) {
                    Log("Usage: gold <hero in this zone> <amount>");
                    continue;
                }
                target->gear.gold = std::uint32_t(std::clamp<long long>(target->gear.gold + amount, 0, 999999));
                SendInventory(*target, std::uint16_t(std::clamp<long long>(amount, 0, 65535)), {});
                SaveProgress(*target);
                Tell(*target, std::format("The realm's keeper {} you {} gold.", amount > 0 ? "gives" : "takes from", std::llabs(amount)));
                Log(std::format("{} now has {} gold", target->name, target->gear.gold));
            } else if (cmd == "save") {
                int n = 0;
                for (auto& [peer, p] : m_players)
                    if (p->joined) SaveProgress(*p), ++n;
                Log(std::format("Saved {} heroes", n));
            } else if (cmd == "backup") {
                Backup();
            } else if (cmd == "shutdown" || cmd == "quit" || cmd == "stop" || cmd == "exit") {
                ServerChat("The realm is closing for now. See you soon!");
                g_running = false;
            } else {
                Log("Unknown command \"" + cmd + "\" (try help)");
            }
        }
    }

    static bool SameName(const std::string& a, const std::string& b) {
        if (a.size() != b.size()) return false;
        for (std::size_t i = 0; i < a.size(); ++i)
            if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
        return true;
    }

    // A copy of the database into backups/ (the newest m_backupKeep are kept).
    void Backup() {
        m_lastBackup = Clock::now();
        try {
            namespace fs = std::filesystem;
            fs::create_directories("backups");
            const std::time_t now = std::time(nullptr);
            std::tm tm{};
#ifdef _WIN32
            localtime_s(&tm, &now);
#else
            localtime_r(&now, &tm);
#endif
            char stamp[32];
            std::strftime(stamp, sizeof stamp, "%Y-%m-%d_%H%M%S", &tm);
            const std::string path = std::format("backups/realms_{}.db", stamp);
            for (auto& [peer, p] : m_players)
                if (p->joined) SaveProgress(*p);
            m_store.Backup(path);
            std::vector<fs::path> old;
            for (const auto& e : fs::directory_iterator("backups"))
                if (e.path().filename().string().rfind("realms_", 0) == 0 && e.path().extension() == ".db") old.push_back(e.path());
            std::sort(old.begin(), old.end());
            for (std::size_t i = 0; i + std::size_t(m_backupKeep) < old.size(); ++i) fs::remove(old[i]);
            Log("Backed up the database to " + path);
        } catch (const std::exception& e) {
            Log(std::string("Backup failed: ") + e.what());
        }
    }

    int Joined() const {
        int n = 0;
        for (const auto& [peer, p] : m_players) n += p->joined;
        return n;
    }

    Player* FindPlayer(std::uint16_t id) {
        for (auto& [peer, p] : m_players)
            if (p->joined && p->id == id) return p.get();
        return nullptr;
    }

    void Send(ENetPeer* peer, const Writer& w, bool reliable) {
        const auto& d = w.Data();
        ENetPacket* packet = nullptr;
        if (auto it = m_players.find(peer); it != m_players.end() && it->second->session.ready) { // sealed (all but the handshake)
            const std::vector<std::uint8_t> sealed = it->second->session.Seal(d.data(), d.size());
            packet = enet_packet_create(sealed.data(), sealed.size(), reliable ? ENET_PACKET_FLAG_RELIABLE : 0);
        } else {
            packet = enet_packet_create(d.data(), d.size(), reliable ? ENET_PACKET_FLAG_RELIABLE : 0);
        }
        m_bytesOut += packet->dataLength;
        enet_peer_send(peer, reliable ? kReliable : kUnreliable, packet);
    }
    void Broadcast(const Writer& w) {
        for (auto& [peer, p] : m_players)
            if (p->joined) Send(peer, w, true);
    }
    void BroadcastIn(Realm realm, const Writer& w) { // to everyone on one map
        for (auto& [peer, p] : m_players)
            if (p->joined && p->realm == realm) Send(peer, w, true);
    }
    // Puts a player on a map (down into the crypt, back up, or just tells them their chest key changed).
    void SendRealm(Player& p) {
        Writer w(Msg::RealmIs);
        w.U8(std::uint8_t(p.realm));
        w.F32(p.state.pos.x);
        w.F32(p.state.pos.y);
        w.U8(p.chestKey ? 1 : 0);
        Send(p.peer, w, true);
    }
    void MoveTo(Player& p, Realm realm, glm::vec2 pos) {
        const bool changed = p.realm != realm;
        p.realm = realm;
        p.state.pos = ZoneOf(realm).Resolve(pos, kPlayerRadius);
        p.queue.clear();
        p.safe = std::max(p.safe, 4.0f);
        if (!changed) return;
        SendRealm(p);
        for (const Battle& b : m_battles)
            if (b.realm == realm) Send(p.peer, StartMessage(b), true);
    }
    static Writer ChatLine(ChatChannel channel, std::uint16_t from, const std::string& name, const std::string& text) {
        Writer w(Msg::ChatOut);
        w.U8(std::uint8_t(channel));
        w.U16(from);
        w.Str(name, kNameMax);
        w.Str(text, kChatMax);
        return w;
    }
    void ServerChat(const std::string& text) { Broadcast(ChatLine(ChatChannel::System, 0, "", text)); }

    void Handle(const ENetEvent& ev) {
        switch (ev.type) {
            case ENET_EVENT_TYPE_CONNECT: {
                auto p = std::make_unique<Player>();
                p->peer = ev.peer;
                enet_peer_timeout(ev.peer, 0, 4000, 10000); // drop a silent client after ~10 s
                m_players[ev.peer] = std::move(p);
                break;
            }
            case ENET_EVENT_TYPE_DISCONNECT: {
                auto it = m_players.find(ev.peer);
                if (it == m_players.end()) break;
                if (it->second->joined) LeaveRealm(*it->second);
                m_players.erase(it);
                break;
            }
            case ENET_EVENT_TYPE_RECEIVE: {
                m_bytesIn += ev.packet->dataLength;
                auto it = m_players.find(ev.peer);
                if (it != m_players.end()) Receive(*it->second, ev.packet->data, ev.packet->dataLength);
                enet_packet_destroy(ev.packet);
                break;
            }
            default: break;
        }
    }

    void Receive(Player& p, const std::uint8_t* data, std::size_t size) {
        if (p.session.ready) { // everything after the handshake is sealed: open it, or drop it
            std::vector<std::uint8_t> plain;
            if (!p.session.Open(data, size, plain)) return;
            return Handle(p, plain.data(), plain.size());
        }
        Reader r(data, size);
        const Msg first = Msg(r.U8());
        const std::uint16_t version = r.U16();
        if (first != Msg::Secure && first != Msg::Hello) return; // (the handshake first; Hello: a game from before it)
        if (first == Msg::Hello || version != kProtocolVersion) {
            Writer w(Msg::Reject); // (in the clear: there's no link yet)
            w.Str("Your game is a different version from the server. Get the new Realms.exe from whoever runs this realm.");
            Send(p.peer, w, true);
            enet_peer_disconnect_later(p.peer, 0);
            return;
        }
        secure::Key once{};
        for (std::uint8_t& b : once) b = r.U8();
        if (!r.Ok()) return;
        const secure::KeyPair serverOnce = secure::KeyPair::Make();
        std::uint8_t check[16];
        secure::Session session = secure::Session::Server(m_key, serverOnce, once, check);
        Writer ok(Msg::SecureOk);
        for (std::uint8_t b : m_key.pub) ok.U8(b);
        for (std::uint8_t b : serverOnce.pub) ok.U8(b);
        for (std::uint8_t b : check) ok.U8(b);
        Send(p.peer, ok, true); // (the last packet in the clear)
        p.session = session;
    }

    void Handle(Player& p, const std::uint8_t* data, std::size_t size) {
        Reader r(data, size);
        const auto type = Msg(r.U8());
        if (type == Msg::Arrive && p.login == Player::Login::None) { // over from the other zone, with a ticket
            crypto::Salt ticket{};
            for (std::uint8_t& b : ticket) b = r.U8();
            if (!r.Ok()) return;
            const auto t = m_store.TakeTicket(ticket);
            const auto hero = t ? m_store.HeroById(t->hero) : std::nullopt;
            const auto account = t ? m_store.AccountById(t->account) : std::nullopt;
            if (!t || !hero || !account || t->zone != m_home) return Reject(p, "That way is closed (the hand-over ran out). Log in again.");
            p.account = account->name, p.accountId = account->id;
            KickOtherSessions(p);
            p.login = Player::Login::In;
            p.heroes = m_store.Heroes(p.accountId);
            for (std::size_t i = 0; i < p.heroes.size(); ++i)
                if (p.heroes[i].id == hero->id) return EnterWorld(p, i, true, t->from);
            return;
        }
        if (type == Msg::Hello && p.login == Player::Login::None) {
            const std::uint16_t version = r.U16();
            const std::string account = CleanAccount(r.Str());
            if (version != kProtocolVersion) return Reject(p, "Your game is a different version from the server.");
            if (!r.Ok()) return;
            if (account.empty()) return Reject(p, "An account name needs 3 to 16 letters or numbers (and _ - . if you like), no spaces.");
            p.account = account;
            const auto row = m_store.FindAccount(account);
            p.accountKnown = row && row->key;
            if (row) p.salt = row->salt;
            else crypto::RandomBytes(p.salt.data(), p.salt.size());
            crypto::RandomBytes(p.nonce.data(), p.nonce.size());
            p.login = Player::Login::Challenged;
            Writer w(Msg::Challenge);
            w.U8(p.accountKnown ? 1 : 0);
            for (std::uint8_t b : p.salt) w.U8(b);
            for (std::uint8_t b : p.nonce) w.U8(b);
            Send(p.peer, w, true);
        } else if (type == Msg::Login && p.login == Player::Login::Challenged) {
            const int mode = r.U8();
            crypto::Digest given{};
            for (std::uint8_t& b : given) b = r.U8();
            if (!r.Ok()) return;
            std::string lower = p.account;
            for (char& c : lower) c = char(std::tolower(static_cast<unsigned char>(c)));
            Strikes& strikes = m_strikes[lower];
            if (strikes.count >= 5 && Seconds() - strikes.since < 60.0) return Reject(p, "Too many wrong passwords for that account. Wait a minute and try again.");
            if (mode == 0) { // log in
                const auto row = m_store.FindAccount(p.account);
                if (!row || !row->key) return Reject(p, "There's no account with that name yet. Choose \"Create account\" to make it.");
                if (!crypto::SameDigest(crypto::Proof(*row->key, p.nonce), given)) {
                    if (Seconds() - strikes.since > 60.0) strikes = {0, Seconds()};
                    ++strikes.count;
                    Log(std::format("Wrong password for {} from {}", p.account, PeerAddress(p.peer)));
                    return Reject(p, "Wrong account name or password.");
                }
                p.accountId = row->id;
                p.account = row->name; // (as it was first written)
            } else { // make the account (or claim one carried over from before accounts)
                if (p.accountKnown) return Reject(p, "That account name is taken. Log in to it, or choose another name.");
                p.accountId = m_store.SetAccountKey(p.account, p.salt, given);
                if (!p.accountId) return Reject(p, "That account name is taken. Log in to it, or choose another name.");
                Log(std::format("Account {} made from {}", p.account, PeerAddress(p.peer)));
            }
            strikes = {};
            KickOtherSessions(p);
            p.login = Player::Login::In;
            m_store.TouchLogin(p.accountId);
            Log(std::format("{} logged in from {}", p.account, PeerAddress(p.peer)));
            SendHeroes(p, 255);
        } else if (type == Msg::HeroCreate && p.login == Player::Login::In && !p.joined) {
            const std::string raw = r.Str();
            const std::string name = CleanName(raw);
            const std::uint8_t cls = r.U8();
            const Look dressed = Look(r.U32()) | (Look(r.U32()) << 32);
            std::uint8_t bought[6] = {};
            for (std::uint8_t& a : bought) a = r.U8();
            std::array<std::uint8_t, MaskArt::kBytes> mask{};
            for (std::uint8_t& b : mask) b = r.U8();
            if (!r.Ok()) return;
            if (raw.find_first_not_of(' ') == std::string::npos) return Notice(p, "Give your hero a name.");
            if (int(p.heroes.size()) >= kHeroesPerAccount) return Notice(p, std::format("An account holds up to {} heroes.", kHeroesPerAccount));
            if (m_store.HeroNameTaken(name)) return Notice(p, std::format("There's already a hero called {}. Choose another name.", name));
            HeroRow h;
            h.account = p.accountId;
            h.name = name;
            h.cls = CharacterClass(std::min<std::uint8_t>(cls, std::uint8_t(CharacterClass::Count) - 1));
            h.look = dressed;
            h.mask = mask;
            Saved fresh;
            if (ValidPointBuy(bought)) std::copy(std::begin(bought), std::end(bought), std::begin(fresh.progress.ability));
            EnsureAbilities(fresh.progress, h.cls);
            // ...and starts with a weapon in hand (the Knight with a buckler too), and boots on. Items by id: see kItems.
            fresh.gear.equipped[int(ItemSlot::MainHand)] = StartMainHand(h.cls);
            fresh.gear.equipped[int(ItemSlot::OffHand)] = StartOffHand(h.cls);
            fresh.gear.equipped[int(ItemSlot::Feet)] = kStartFeet;
            h.progress = SavedLine(fresh);
            if (!m_store.AddHero(h)) return Notice(p, std::format("There's already a hero called {}. Choose another name.", name));
            Log(std::format("{} made {} the {}", p.account, name, ClassName(h.cls)));
            p.heroes = m_store.Heroes(p.accountId);
            if (m_home != Realm::Valley && !p.heroes.empty()) // (made at another zone's server, as a test does: it starts there)
                m_store.SetZone(p.heroes.back().id, m_home), p.heroes.back().zone = m_home;
            SendHeroes(p, std::uint8_t(p.heroes.size() - 1));
        } else if (type == Msg::HeroDelete && p.login == Player::Login::In && !p.joined) {
            const std::size_t i = r.U8();
            if (!r.Ok() || i >= p.heroes.size()) return;
            Log(std::format("{} let {} the {} go", p.account, p.heroes[i].name, ClassName(p.heroes[i].cls)));
            m_store.DeleteHero(p.heroes[i].id);
            SendHeroes(p, 0);
        } else if (type == Msg::HeroEdit && p.login == Player::Login::In && !p.joined) {
            const std::size_t i = r.U8();
            const Look dressed = Look(r.U32()) | (Look(r.U32()) << 32);
            std::array<std::uint8_t, MaskArt::kBytes> mask{};
            for (std::uint8_t& b : mask) b = r.U8();
            if (!r.Ok() || i >= p.heroes.size()) return;
            m_store.SetLook(p.heroes[i].id, dressed, mask);
            SendHeroes(p, std::uint8_t(i));
        } else if (type == Msg::HeroPlay && p.login == Player::Login::In && !p.joined) {
            const std::size_t i = r.U8();
            if (!r.Ok() || i >= p.heroes.size()) return;
            if (p.heroes[i].zone != m_home) return HandOver(p, p.heroes[i].id, p.heroes[i].zone); // (they were last in the other zone)
            EnterWorld(p, i, false);
        } else if (type == Msg::LeaveWorld && p.joined) {
            LeaveRealm(p);
            SendHeroes(p, 255);
        } else if (type == Msg::Input && p.joined) {
            const int count = std::min<int>(r.U8(), 8);
            MoveInput batch[8];
            for (int i = 0; i < count; ++i) {
                batch[i].seq = r.U32();
                batch[i].dx = r.I8();
                batch[i].dz = r.I8();
                batch[i].flags = r.U8();
            }
            if (!r.Ok()) return;
            for (int i = count - 1; i >= 0; --i) // oldest first; skip the copies we already have
                if (batch[i].seq > p.newestSeq) {
                    p.queue.push_back(batch[i]);
                    p.newestSeq = batch[i].seq;
                }
            while (p.queue.size() > 12) p.queue.pop_front(); // a flood (or a cheat) can't bank moves
        } else if (type == Msg::Chat && p.joined) {
            const auto channel = ChatChannel(r.U8());
            const std::string to = r.Str();
            const std::string text = CleanChat(r.Str());
            if (!r.Ok() || text.empty()) return;
            if (channel == ChatChannel::Party) {
                const Party* party = PartyOf(p);
                if (!party) return Tell(p, "You're not in a party. Invite someone: /invite <name>");
                for (std::uint16_t id : party->members)
                    if (Player* m = FindPlayer(id)) Send(m->peer, ChatLine(ChatChannel::Party, p.id, p.name, text), true);
                Log(std::format("<{} to party> {}", p.name, text));
            } else if (channel == ChatChannel::Whisper) {
                Player* them = FindByName(to);
                if (!them) return Tell(p, std::format("No hero called {} is in the realm.", to));
                if (them == &p) return Tell(p, "Talking to yourself?");
                Send(them->peer, ChatLine(ChatChannel::Whisper, p.id, p.name, text), true);
                Send(p.peer, ChatLine(ChatChannel::WhisperSent, them->id, them->name, text), true);
                them->lastWhisper = p.id;
            } else {
                Broadcast(ChatLine(ChatChannel::Say, p.id, p.name, text));
                Log(std::format("<{}> {}", p.name, text));
            }
        } else if (type == Msg::PartyAct && p.joined) {
            const auto action = PartyAction(r.U8());
            const std::string name = r.Str();
            if (!r.Ok()) return;
            OnPartyAct(p, action, name);
        } else if (type == Msg::SpendPoint && p.joined) {
            const int stat = r.U8();
            if (!r.Ok() || p.battle) return; // (not mid-fight)
            if (stat >= 10 && stat < 10 + int(Ability::Count)) { // an ability point (levels 4, 8, ...)
                std::uint8_t& score = p.progress.ability[stat - 10];
                if (p.progress.asi == 0 || score >= kAbilityMax) return;
                --p.progress.asi;
                ++score;
            } else {
                if (stat >= int(Stat::Count) || p.progress.points == 0) return;
                --p.progress.points;
                ++p.progress.spent[stat];
            }
            ClampHealth(p);
            SendProgress(p, 0, 0);
            SaveProgress(p);
        } else if (type == Msg::ItemAct && p.joined) {
            const auto action = ItemAction(r.U8());
            const std::size_t arg = r.U8();
            if (!r.Ok() || p.battle) return; // (gear can't change mid-fight)
            Gear& g = p.gear;
            auto shown = [&g] { return std::array{g.equipped[int(ItemSlot::Head)], g.equipped[int(ItemSlot::MainHand)], g.equipped[int(ItemSlot::OffHand)], g.equipped[int(ItemSlot::Feet)]}; };
            const auto shownBefore = shown();
            if (action == ItemAction::Equip && arg < g.bag.size()) {
                const ItemDef* item = Item(g.bag[arg]);
                if (!item) return;
                int to = int(item->slot);
                if (item->slot == ItemSlot::RingRight && g.equipped[to] && !g.equipped[int(ItemSlot::RingLeft)]) to = int(ItemSlot::RingLeft); // (the free hand)
                // a two-handed weapon and an off-hand item don't go together: the other one comes off
                std::uint8_t& mainHand = g.equipped[int(ItemSlot::MainHand)];
                std::uint8_t& offHand = g.equipped[int(ItemSlot::OffHand)];
                const std::uint8_t bumped = to == int(ItemSlot::MainHand) && TwoHanded(g.bag[arg]) ? offHand
                                          : to == int(ItemSlot::OffHand) && TwoHanded(mainHand)     ? mainHand
                                                                                                     : std::uint8_t(0);
                const bool swapsBack = g.equipped[to] != 0; // (what was worn takes the equipped item's place)
                if (bumped && !swapsBack && int(g.bag.size()) >= kBagMax) return; // (no room in the bag for it)
                std::swap(g.bag[arg], g.equipped[to]); // what was worn goes back in the bag
                if (g.bag[arg] == 0) g.bag.erase(g.bag.begin() + std::ptrdiff_t(arg));
                if (bumped) {
                    g.bag.push_back(bumped);
                    (to == int(ItemSlot::MainHand) ? offHand : mainHand) = 0;
                }
            } else if (action == ItemAction::Unequip && arg < std::size_t(ItemSlot::Count) && g.equipped[arg] && int(g.bag.size()) < kBagMax) {
                g.bag.push_back(g.equipped[arg]);
                g.equipped[arg] = 0;
            } else if (action == ItemAction::Sell && arg < g.bag.size()) {
                if (const ItemDef* item = Item(g.bag[arg])) g.gold += std::uint32_t(SellPrice(item->value, p.progress.AbilityMod(Ability::Cha)));
                g.bag.erase(g.bag.begin() + std::ptrdiff_t(arg));
            } else {
                return;
            }
            ClampHealth(p); // (gear with Health taken off)
            SendInventory(p, 0, {});
            if (shown() != shownBefore) Broadcast(Info(p)); // (everyone sees the new helmet, weapon, shield or boots)
            SendProgress(p, 0, 0);
            SaveProgress(p);
        } else if (type == Msg::WorldAct && p.joined) {
            const auto action = WorldAction(r.U8());
            const int arg = r.U16();
            if (!r.Ok() || p.battle) return;
            const int most = MaxHp(p);
            std::uint8_t made[int(Mat::Count)] = {};
            if (action == WorldAction::Travel && p.realm == m_home && p.inside == Place::World && !p.battle) { // through a gate: over to that zone
                const Zone::Way* way = m_zone.WayNear(p.state.pos, kGateRange + 1.0f);
                if (!way) return;
                const Realm to = way->to;
                SaveProgress(p);
                const std::int64_t heroId = p.heroId;
                const std::string name = p.name;
                LeaveRealm(p);
                p.name = name;
                return HandOver(p, heroId, to);
            }
            if (action == WorldAction::Descend && p.realm == m_home && p.inside == Place::World && glm::distance(p.state.pos, m_zone.Gate()) < kGateRange) {
                MoveTo(p, Below(m_home), m_under.Gate());
                Log(std::format("{} went down into {}", p.name, RealmName(Below(m_home))));
                return;
            } else if (action == WorldAction::Ascend && p.realm == Below(m_home) &&
                       (glm::distance(p.state.pos, m_under.Gate()) < kGateRange || glm::distance(p.state.pos, m_under.Crystal()) < kGateRange)) {
                MoveTo(p, m_home, m_zone.Gate() + glm::vec2(0.0f, 1.5f));
                Log(std::format("{} came back up from {}", p.name, RealmName(Below(m_home))));
                return;
            } else if (action == WorldAction::OpenChest && p.realm == Below(m_home) && p.chestKey && glm::distance(p.state.pos, m_under.Chest()) < kGateRange) {
                // the boss's hoard: gold, Ember Cores, iron and bones, and uncommon gear (the Hollow Witch's: twice as rich, two pieces;
                // the Sun King's: richer still, two pieces and one of the rare ones)
                p.chestKey = false;
                const bool witch = m_home == Realm::Darkwood, king = m_home == Realm::Sunscar;
                const int gold = king ? 380 + m_lootRng.Int(181) : witch ? 200 + m_lootRng.Int(121) : 90 + m_lootRng.Int(61);
                p.gear.gold += std::uint32_t(gold);
                made[int(Mat::Ember)] = king ? 8 : witch ? 5 : 2, made[int(Mat::Iron)] = king ? 8 : witch ? 6 : 4, made[int(Mat::Bone)] = king ? 8 : witch ? 6 : 4;
                for (int m = 0; m < int(Mat::Count); ++m) p.gear.mats[m] = std::uint16_t(std::min(999, p.gear.mats[m] + made[m]));
                std::vector<std::uint8_t> pool, kept;
                for (int id = 1; id <= ItemCount(); ++id)
                    if (Item(std::uint8_t(id))->rarity == Rarity::Uncommon) pool.push_back(std::uint8_t(id));
                if (king) { // one rare piece among the gold
                    std::vector<std::uint8_t> rares;
                    for (int id = 1; id <= ItemCount(); ++id)
                        if (Item(std::uint8_t(id))->rarity == Rarity::Rare && Item(std::uint8_t(id))->slot != ItemSlot::Head) rares.push_back(std::uint8_t(id));
                    const std::uint8_t item = rares[std::size_t(m_lootRng.Int(int(rares.size())))];
                    if (int(p.gear.bag.size()) < kBagMax) p.gear.bag.push_back(item), kept.push_back(item);
                    else p.gear.gold += std::uint32_t(Item(item)->value);
                }
                for (int n = 0; n < (witch || king ? 2 : 1); ++n) {
                    const std::uint8_t item = pool[std::size_t(m_lootRng.Int(int(pool.size())))];
                    if (int(p.gear.bag.size()) < kBagMax) p.gear.bag.push_back(item), kept.push_back(item);
                    else p.gear.gold += std::uint32_t(Item(item)->value);
                }
                SendInventory(p, gold, kept, made);
                SendRealm(p);
                ++m_chests;
                ServerChat(std::format("{} opened {}'s hoard!", p.name, BossName(Below(m_home))));
            } else if (action == WorldAction::Enter && p.realm == m_home && p.inside == Place::World && (arg == int(Place::Inn) || arg == int(Place::Smith) || arg == int(Place::Shop)) &&
                glm::distance(p.state.pos, m_zone.Door(Place(arg))) < kDoorRange) {
                p.inside = Place(arg);
                p.state.locked = true;
                p.queue.clear();
                SendWhere(p);
                if (p.inside == Place::Shop) SendShop(p);
                return;
            } else if (action == WorldAction::Leave && p.inside != Place::World) {
                p.state.pos = m_zone.Door(p.inside);
                p.inside = Place::World;
                p.state.locked = false;
                p.queue.clear();
                SendWhere(p);
                return;
            } else if (action == WorldAction::Rest && p.inside == Place::Inn) {
                p.hp = most;
                Tell(p, "You sleep at the inn and wake up rested.");
            } else if (action == WorldAction::BuyPotion && p.inside == Place::Inn && p.potions < kPotionsMax &&
                       p.gear.gold >= std::uint32_t(BuyPrice(kPotionPrice, p.progress.AbilityMod(Ability::Cha)))) {
                p.gear.gold -= std::uint32_t(BuyPrice(kPotionPrice, p.progress.AbilityMod(Ability::Cha)));
                ++p.potions;
                SendInventory(p, 0, {});
            } else if (action == WorldAction::Buy && p.inside == Place::Shop) { // off the shop's shelves
                const auto id = std::uint8_t(arg);
                const int price = BuyPrice(ShopPrice(id), p.progress.AbilityMod(Ability::Cha));
                if (std::find(m_stock.begin(), m_stock.end(), id) == m_stock.end() || price <= 0) return Notice(p, "That isn't on the shelves any more.");
                if (int(p.gear.bag.size()) >= kBagMax) return Notice(p, "Your bag is full. Sell something first.");
                if (p.gear.gold < std::uint32_t(price)) return Notice(p, "You don't have enough gold for that.");
                p.gear.gold -= std::uint32_t(price);
                p.gear.bag.push_back(id);
                ++m_bought;
                Tell(p, std::format("Bought: {} for {} gold.", Item(id)->name, price));
                SendInventory(p, 0, {id});
            } else if (action == WorldAction::Quest) {
                return OnQuest(p, arg & 0xff, QuestOp(arg >> 8));
            } else if (action == WorldAction::DrinkPotion && p.potions > 0 && p.hp < most) {
                --p.potions;
                p.hp = std::min(most, p.hp + kPotionHeal);
            } else if (action == WorldAction::Gather && p.realm == m_home && p.inside == Place::World && arg < int(m_nodeTimer.size()) && m_nodeTimer[std::size_t(arg)] <= 0.0f) {
                const ResourceNode& node = m_zone.Nodes()[std::size_t(arg)];
                if (glm::distance(p.state.pos, node.pos) > kGatherRange + 0.6f) return;
                const int yield = GatherYield(p.gear, node.kind);
                if (yield == 0) return Tell(p, "You need a pickaxe to mine iron. The smith in town makes them.");
                const int mat = int(NodeGives(node.kind));
                p.gear.mats[mat] = std::uint16_t(std::min(999, p.gear.mats[mat] + yield));
                made[mat] = std::uint8_t(yield);
                m_nodeTimer[std::size_t(arg)] = NodeRespawnSeconds(node.kind);
                ++m_gathered;
                Writer w(Msg::NodeState);
                w.U16(std::uint16_t(arg));
                w.U8(0);
                Broadcast(w);
                SendInventory(p, 0, {}, made);
                AdvanceQuests(p, QuestKind::Gather, std::uint8_t(mat), yield, m_home);
            } else if (action == WorldAction::Craft && arg < RecipeCount() && p.inside == GetRecipe(arg).where && !CraftBlocked(p.gear, p.potions, GetRecipe(arg), p.progress.AbilityMod(Ability::Cha))) {
                const Recipe& recipe = GetRecipe(arg);
                PayFor(p.gear, recipe, p.progress.AbilityMod(Ability::Cha));
                std::vector<std::uint8_t> items;
                if (recipe.kind == CraftKind::Tool) p.gear.tools = std::uint8_t(p.gear.tools | (1 << recipe.result));
                else if (recipe.kind == CraftKind::Potion) ++p.potions;
                else p.gear.bag.push_back(recipe.result), items.push_back(recipe.result);
                ++m_crafted;
                Tell(p, std::format("Made: {}.", RecipeName(recipe)));
                SendInventory(p, 0, items);
            } else {
                return;
            }
            SendProgress(p, 0, 0);
            SaveProgress(p);
        } else if (type == Msg::BattleAct && p.joined) {
            const auto action = BattleAction(r.U8());
            const int i = r.U8(), j = r.U8();
            UnitKey target;
            target.side = r.U8();
            target.id = r.U16();
            if (r.Ok()) HandleAct(p, action, i, j, target);
        }
    }

    // The realm's time of day (Shared.h: DayFraction), from this server's clock (REALMS_HOUR: a test, a fixed hour).
    static std::int64_t Now() {
        static const char* fixed = std::getenv("REALMS_HOUR");
        if (fixed) return std::int64_t(std::atof(fixed) / 24.0 * double(kDaySeconds));
        return std::int64_t(std::time(nullptr));
    }
    static bool Night() { return IsNight(DayFraction(Now())); }


    // One session an account (on this zone's server): the older one goes.
    void KickOtherSessions(Player& p) {
        for (auto& [peer, other] : m_players)
            if (other.get() != &p && other->accountId == p.accountId && other->login == Player::Login::In) {
                if (other->joined) LeaveRealm(*other);
                other->accountId = 0;
                Reject(*other, "You logged in from somewhere else.");
            }
    }

    // This server's own key (realms_server.key next to it, made the first time; keep it to keep your
    // players' games trusting this server).
    static secure::KeyPair LoadOrMakeKey() {
        {
            std::ifstream in("realms_server.key");
            std::string hex;
            secure::Key secret{};
            if (in >> hex && secure::FromHex(hex, secret)) return secure::KeyPair::FromSecret(secret);
        }
        const secure::KeyPair k = secure::KeyPair::Make();
        std::ofstream out("realms_server.key", std::ios::trunc);
        out << secure::Hex(k.secret) << "\n";
        return k;
    }

    // Over to the other zone's server: a ticket in the database (they share it), and where to go.
    void HandOver(Player& p, std::int64_t heroId, Realm zone) {
        crypto::Salt ticket{};
        crypto::RandomBytes(ticket.data(), ticket.size());
        m_store.SetZone(heroId, zone);
        m_store.AddTicket(ticket, {heroId, p.accountId, zone, m_home});
        const Link& link = m_links[std::size_t(zone)];
        Writer w(Msg::Travel);
        w.U8(std::uint8_t(zone));
        w.Str(link.host, 64);
        w.U16(link.port);
        for (std::uint8_t b : ticket) w.U8(b);
        Send(p.peer, w, true);
        Log(std::format("{} heads for {}", p.name.empty() ? p.account : p.name, RealmName(zone)));
        enet_peer_disconnect_later(p.peer, 0);
        p.login = Player::Login::None;
    }

    // Into this zone as one of their heroes: at the town square, or (over from another zone) at the gate from it.
    void EnterWorld(Player& p, std::size_t index, bool arriving, Realm from = Realm::Valley) {
        if (Joined() >= m_max) return arriving ? Reject(p, "The realm is full. Try again in a moment.") : Notice(p, "The realm is full. Try again in a moment.");
        const HeroRow hero = p.heroes[index];
        { // a clean slate in the world (the account stays)
            Player fresh;
            fresh.peer = p.peer, fresh.login = p.login, fresh.account = p.account, fresh.accountId = p.accountId, fresh.heroes = p.heroes;
            fresh.session = p.session;
            p = std::move(fresh);
        }
        p.joined = true;
        p.heroId = hero.id;
        p.id = NextId();
        p.name = hero.name;
        p.cls = hero.cls;
        p.realm = m_home;
        const glm::vec2 gate = m_zone.WayTo(from);
        p.state.pos = arriving ? m_zone.Resolve(gate + glm::normalize(m_zone.TownSquare() - gate) * 3.0f, kPlayerRadius) : m_zone.SpawnPoint(p.id);
        if (const char* road = std::getenv("REALMS_ROAD_START"); road && !arriving) { // (a test: by the road out; REALMS_ROAD_START=sunscar: by that one)
            const glm::vec2 at = m_zone.WayTo(ZoneFromKey(road).value_or(m_zone.Ways().front().to));
            p.state.pos = m_zone.Resolve(at + glm::normalize(m_zone.TownSquare() - at) * 6.0f, kPlayerRadius);
        }
        p.state.yaw = 3.14159f;
        p.look = hero.look;
        p.mask = hero.mask;
        const Saved saved = ParseSaved(hero.progress);
        p.progress = saved.progress, p.gear = saved.gear, p.hp = saved.hp, p.potions = saved.potions;
        EnsureAbilities(p.progress, p.cls); // (older heroes: their class's spread)
        p.quests = ParseQuests(hero.quests);
        if (const char* lv = std::getenv("REALMS_TEST_LEVEL")) p.progress.level = std::uint8_t(std::max<int>(p.progress.level, std::clamp(std::atoi(lv), 1, kMaxLevel))); // (a test)
        if (const char* gift = std::getenv("REALMS_TEST_GOLD")) p.gear.gold = std::max<std::uint32_t>(p.gear.gold, std::uint32_t(std::atoi(gift))); // (a test)
        ClampHealth(p);
        m_store.TouchPlayed(p.heroId);
        m_store.SetZone(p.heroId, m_home);

        Writer welcome(Msg::Welcome);
        welcome.U16(p.id);
        welcome.U32(m_tick);
        welcome.F32(p.state.pos.x);
        welcome.F32(p.state.pos.y);
        welcome.U8(std::uint8_t(m_home));
        Send(p.peer, welcome, true);
        for (auto& [peer, other] : m_players) // tell the newcomer who's here, and everyone about the newcomer
            if (other->joined) {
                Send(p.peer, Info(*other), true);
                if (other.get() != &p) Send(peer, Info(p), true);
            }
        for (const Battle& b : m_battles)
            if (b.realm == p.realm) Send(p.peer, StartMessage(b), true); // battles already going on
        SendProgress(p, 0, 0);
        SendInventory(p, 0, {});
        SendNodes(p);
        SendQuests(p);
        {
            Writer clock(Msg::Clock);
            clock.U32(std::uint32_t(Now()));
            Send(p.peer, clock, true);
            if (m_wb.phase) Send(p.peer, WorldBossMessage(), true);
        }
        Log(std::format("{} (#{}, level {} {}, account {}) {} from {} - {} players", p.name, p.id, p.progress.level, ClassName(p.cls), p.account,
                        arriving ? "arrived" : "joined", PeerAddress(p.peer), Joined()));
        ServerChat(p.name + (arriving ? std::format(" arrived from {}.", RealmName(from)) : std::string(" entered the realm.")));
        if (std::getenv("REALMS_CRYPT_START")) MoveTo(p, Below(m_home), m_under.BossHall() + glm::vec2(-17.0f, -3.0f)); // (a test: straight to the boss's door)
    }

    void Notice(Player& p, const std::string& text) {
        Writer w(Msg::Notice);
        w.Str(text);
        Send(p.peer, w, true);
    }

    // Out of the realm (logging off, or back to their heroes): out of any battle, saved, and gone from
    // everyone's screens.
    void LeaveRealm(Player& p) {
        if (!p.joined) return;
        Log(std::format("{} (#{}) left", p.name, p.id));
        LeaveParty(p, false);
        LeaveBattle(p);
        SaveProgress(p);
        p.joined = false;
        Writer w(Msg::PlayerLeft);
        w.U16(p.id);
        Broadcast(w);
        ServerChat(p.name + " left the realm.");
    }

    // The account's heroes, as its hero screen shows them. pick: which to select (255: leave it).
    void SendHeroes(Player& p, std::uint8_t pick) {
        p.heroes = m_store.Heroes(p.accountId);
        Writer w(Msg::Heroes);
        w.Str(p.account);
        w.U8(p.heroes.empty() ? 255 : pick == 255 ? 255 : std::min<std::uint8_t>(pick, std::uint8_t(p.heroes.size() - 1)));
        w.U8(std::uint8_t(p.heroes.size()));
        for (const HeroRow& h : p.heroes) {
            const Saved s = ParseSaved(h.progress);
            w.Str(h.name, kNameMax);
            w.U8(std::uint8_t(h.cls));
            w.U8(s.progress.level);
            w.U32(std::uint32_t(h.look));
            w.U32(std::uint32_t(h.look >> 32));
            for (std::uint8_t b : h.mask) w.U8(b);
            for (ItemSlot slot : {ItemSlot::Head, ItemSlot::MainHand, ItemSlot::OffHand, ItemSlot::Feet}) w.U8(s.gear.equipped[int(slot)]);
            w.U8(h.needsLook ? 1 : 0);
        }
        Send(p.peer, w, true);
    }

    void Reject(Player& p, const std::string& reason) {
        Writer w(Msg::Reject);
        w.Str(reason);
        Send(p.peer, w, true);
        enet_peer_disconnect_later(p.peer, 0);
        p.login = Player::Login::None;
    }

    Writer Info(const Player& p) {
        Writer w(Msg::PlayerInfo);
        w.U16(p.id);
        w.Str(p.name, kNameMax);
        w.U8(std::uint8_t(p.cls));
        w.U8(p.progress.level);
        w.U32(std::uint32_t(p.look));
        w.U32(std::uint32_t(p.look >> 32));
        for (std::uint8_t b : p.mask) w.U8(b);
        w.U8(p.gear.equipped[int(ItemSlot::Head)]);
        w.U8(p.gear.equipped[int(ItemSlot::MainHand)]);
        w.U8(p.gear.equipped[int(ItemSlot::OffHand)]);
        w.U8(p.gear.equipped[int(ItemSlot::Feet)]);
        return w;
    }

    std::uint16_t NextId() {
        for (std::uint16_t id = 1;; ++id) {
            bool used = false;
            for (auto& [peer, p] : m_players) used |= p->joined && p->id == id;
            if (!used) return id;
        }
    }

    static std::string PeerAddress(ENetPeer* peer) {
        char ip[64] = "?";
        enet_address_get_host_ip(&peer->address, ip, sizeof(ip));
        return std::format("{}:{}", ip, peer->address.port);
    }

    // ======================================================================================
    // Growth: each hero's level, gear, health and the rest are kept in the database (Store.h), as one
    // line of numbers, saved whenever they change.
    // ======================================================================================
    struct Saved {
        Progress progress;
        Gear gear;
        int hp = -1;
        std::uint8_t potions = kPotionsStart;
    };

    // Health: what a hero has left is kept between battles.
    static int MaxHp(const Player& p) { return HeroStats(p.cls, p.progress, p.gear).hp; }
    static void ClampHealth(Player& p) {
        const int most = MaxHp(p);
        if (p.hp < 0 || p.hp > most) p.hp = most;
        p.hp = std::max(1, p.hp);
    }
    static void CarryHealth(Player& p, const Battle& b) { // out of a battle: as they left it (felled: barely standing)
        for (const BattleUnit& u : b.units)
            if (u.side == kHeroes && u.id == p.id) {
                p.hp = u.alive ? std::max<int>(1, u.hp) : 1;
                p.potions = u.potions;
            }
    }

    // The line: level xp points spent x6 gold equipped x3 bagCount bag... hp potions materials x6 tools abilities x6 abilityPoints
    // head, then the off hand, arms, legs, feet, right ring, left ring and belt (slots 4 to 10). (The same as each line of the old
    // realms_characters.txt after its "Name/Class<tab>", so those carry straight over.)
    static Saved ParseSaved(const std::string& line) {
        Saved s;
        std::istringstream row(line);
        std::vector<long> v;
        for (long x; row >> x;) v.push_back(x);
        constexpr std::size_t stats = 6;
        if (v.size() < 3 + stats) return s;
        s.progress.level = std::uint8_t(std::clamp<long>(v[0], 1, kMaxLevel));
        s.progress.xp = std::uint32_t(std::max<long>(0, v[1]));
        s.progress.points = std::uint8_t(std::clamp<long>(v[2], 0, 255));
        for (std::size_t k = 0; k < stats; ++k) s.progress.spent[k] = std::uint8_t(std::clamp<long>(v[3 + k], 0, 255));
        const std::size_t g = 3 + stats; // gold, equipped x3, bag count, bag...
        if (v.size() >= g + 5) {
            s.gear.gold = std::uint32_t(std::max<long>(0, v[g]));
            for (std::size_t k = 0; k < 3; ++k) s.gear.equipped[k] = std::uint8_t(std::clamp<long>(v[g + 1 + k], 0, ItemCount()));
            for (std::size_t k = g + 5; k < v.size() && k < g + 5 + std::size_t(std::clamp<long>(v[g + 4], 0, kBagMax)); ++k)
                if (v[k] >= 1 && v[k] <= ItemCount()) s.gear.bag.push_back(std::uint8_t(v[k]));
            const std::size_t h = g + 5 + std::size_t(std::clamp<long>(v[g + 4], 0, kBagMax)); // (older lines stop before these)
            if (v.size() >= h + 2) s.hp = v[h] < 0 ? -1 : int(std::max<long>(1, v[h])), s.potions = std::uint8_t(std::clamp<long>(v[h + 1], 0, kPotionsMax));
            if (v.size() >= h + 2 + std::size_t(Mat::Count) + 1) { // materials, tools
                for (std::size_t m = 0; m < std::size_t(Mat::Count); ++m) s.gear.mats[m] = std::uint16_t(std::clamp<long>(v[h + 2 + m], 0, 999));
                s.gear.tools = std::uint8_t(std::clamp<long>(v[h + 2 + std::size_t(Mat::Count)], 0, 7));
            }
            if (const std::size_t at = h + 3 + std::size_t(Mat::Count); v.size() >= at + 7) { // ability scores, ability points
                for (std::size_t a = 0; a < 6; ++a) s.progress.ability[a] = std::uint8_t(std::clamp<long>(v[at + a], kAbilityMin - 5, kAbilityMax));
                s.progress.asi = std::uint8_t(std::clamp<long>(v[at + 6], 0, 40));
                if (v.size() >= at + 8) s.gear.equipped[int(ItemSlot::Head)] = std::uint8_t(std::clamp<long>(v[at + 7], 0, ItemCount()));
                for (std::size_t k = 4; k < std::size_t(ItemSlot::Count) && v.size() >= at + 4 + k + 1; ++k)
                    s.gear.equipped[k] = std::uint8_t(std::clamp<long>(v[at + 4 + k], 0, ItemCount()));
            }
        }
        return s;
    }

    static std::string SavedLine(const Saved& s) {
        std::ostringstream out;
        out << int(s.progress.level) << ' ' << s.progress.xp << ' ' << int(s.progress.points);
        for (std::uint8_t n : s.progress.spent) out << ' ' << int(n);
        out << ' ' << s.gear.gold << ' ' << int(s.gear.equipped[0]) << ' ' << int(s.gear.equipped[1]) << ' ' << int(s.gear.equipped[2]) << ' ' << s.gear.bag.size();
        for (std::uint8_t id : s.gear.bag) out << ' ' << int(id);
        out << ' ' << s.hp << ' ' << int(s.potions);
        for (std::uint16_t n : s.gear.mats) out << ' ' << n;
        out << ' ' << int(s.gear.tools);
        for (std::uint8_t a : s.progress.ability) out << ' ' << int(a);
        out << ' ' << int(s.progress.asi) << ' ' << int(s.gear.equipped[int(ItemSlot::Head)]);
        for (std::size_t k = 4; k < std::size_t(ItemSlot::Count); ++k) out << ' ' << int(s.gear.equipped[k]);
        return out.str();
    }

    void SaveProgress(const Player& p) {
        if (p.heroId) m_store.SaveProgress(p.heroId, SavedLine({p.progress, p.gear, p.hp, p.potions}));
    }

    // Before accounts, heroes were kept by name and class in realms_characters.txt. The first time the server
    // starts with a database, each one moves in: into an account named after it, with no password yet - the
    // first to log in to that account (choosing "Create account") sets one. Their looks were kept on the
    // players' computers; the game sends them up the first time. The old file is then renamed.
    static constexpr const char* kDatabase = "realms.db";
    static constexpr const char* kOldSaves = "realms_characters.txt";

    void ImportOldSaves() {
        std::ifstream in(kOldSaves);
        if (!in.is_open()) return;
        int moved = 0;
        m_store.Begin();
        for (std::string line; std::getline(in, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto tab = line.find('\t'), slash = line.find('/');
            if (tab == std::string::npos || slash == std::string::npos || slash > tab) continue;
            const std::string name = line.substr(0, slash), className = line.substr(slash + 1, tab - slash - 1);
            int cls = -1;
            for (int c = 0; c < int(CharacterClass::Count); ++c)
                if (className == ClassName(CharacterClass(c))) cls = c;
            if (cls < 0 || CleanName(name).empty() || m_store.FindHero(name, CharacterClass(cls))) continue;
            HeroRow h;
            std::string account = CleanAccount(name);
            if (account.empty()) account = CleanAccount(name + "_hero"); // (too short, or a space in it)
            if (account.empty()) { // (other characters: letters and digits only)
                for (char c : name)
                    if (std::isalnum(static_cast<unsigned char>(c))) account.push_back(c);
                account = CleanAccount(account + "_hero");
            }
            if (account.empty()) continue;
            h.account = m_store.AddUnclaimedAccount(account);
            h.name = name;
            h.cls = CharacterClass(cls);
            h.progress = line.substr(tab + 1);
            h.needsLook = true;
            if (h.account && m_store.AddHero(h)) ++moved;
        }
        m_store.Commit();
        in.close();
        std::rename(kOldSaves, "realms_characters.imported.txt");
        Log(std::format("Moved {} heroes from {} into the database (the old file is now realms_characters.imported.txt)", moved, kOldSaves));
    }

    // realms_grants.txt, if it's there: items to hand to saved heroes when the server starts. One a line:
    // "Name/Class <tab> item" (the item's number or its name). Each goes into the hero's bag (if there's room);
    // lines that can't be given yet (an unknown hero, a full bag) stay in the file for next time.
    void ApplyGrants() {
        std::ifstream in("realms_grants.txt");
        if (!in.is_open()) return;
        std::vector<std::string> keep;
        for (std::string line; std::getline(in, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const auto tab = line.find('\t'), slash = line.find('/');
            if (line.empty() || line[0] == '#' || tab == std::string::npos || slash == std::string::npos || slash > tab) {
                if (!line.empty()) keep.push_back(line);
                continue;
            }
            const std::string name = line.substr(0, slash), className = line.substr(slash + 1, tab - slash - 1), what = line.substr(tab + 1);
            std::uint8_t id = 0;
            for (int i = 1; i <= ItemCount(); ++i)
                if (what == Item(std::uint8_t(i))->name || what == std::to_string(i)) id = std::uint8_t(i);
            std::optional<HeroRow> hero;
            for (int c = 0; c < int(CharacterClass::Count); ++c)
                if (className == ClassName(CharacterClass(c))) hero = m_store.FindHero(name, CharacterClass(c));
            Saved s = hero ? ParseSaved(hero->progress) : Saved{};
            if (!id || !hero || int(s.gear.bag.size()) >= kBagMax) {
                keep.push_back(line);
                continue;
            }
            s.gear.bag.push_back(id);
            m_store.SaveProgress(hero->id, SavedLine(s));
            Log(std::format("Gave {} the {}", hero->name, Item(id)->name));
        }
        in.close();
        if (keep.empty()) std::remove("realms_grants.txt");
        else {
            std::ofstream out("realms_grants.txt", std::ios::trunc);
            for (const std::string& l : keep) out << l << '\n';
        }
    }

    // --- quests (Battle.h): taken from the town's quest-giver, done anywhere in the zone, handed back in for the reward ---
    static std::vector<Player::QuestHeld> ParseQuests(const std::string& text) {
        std::vector<Player::QuestHeld> out(static_cast<std::size_t>(QuestCount()));
        std::istringstream in(text);
        for (int id, state, count; in >> id >> state >> count;)
            if (id >= 0 && id < QuestCount()) out[std::size_t(id)] = {QuestState(std::clamp(state, 0, 3)), std::uint16_t(std::clamp(count, 0, 65535))};
        return out;
    }

    void SaveQuests(const Player& p) {
        std::ostringstream out;
        for (std::size_t i = 0; i < p.quests.size(); ++i)
            if (p.quests[i].state != QuestState::Open) out << i << ' ' << int(p.quests[i].state) << ' ' << p.quests[i].count << ' ';
        if (p.heroId) m_store.SaveQuests(p.heroId, out.str());
    }

    void SendQuests(Player& p) {
        Writer w(Msg::Quests);
        int n = 0;
        for (const auto& q : p.quests) n += q.state != QuestState::Open;
        w.U8(std::uint8_t(n));
        for (std::size_t i = 0; i < p.quests.size(); ++i)
            if (p.quests[i].state != QuestState::Open) w.U8(std::uint8_t(i)), w.U8(std::uint8_t(p.quests[i].state)), w.U16(p.quests[i].count);
        Send(p.peer, w, true);
    }

    // Something happened that a quest may want: skeletons felled (target: the Region, in `realm`), a boss, resources gathered.
    void AdvanceQuests(Player& p, QuestKind kind, std::uint8_t target, int amount, Realm realm) {
        bool changed = false;
        for (int id = 0; id < QuestCount(); ++id) {
            auto& held = p.quests[std::size_t(id)];
            const QuestDef& q = Quest(id);
            if (held.state != QuestState::Active || q.kind != kind || HomeZone(realm) != q.zone || amount <= 0) continue; // (the zone, or the dungeon under it)
            if (kind == QuestKind::Boss && IsSurface(realm)) continue;
            if (kind == QuestKind::Slay && q.target != kAnyRegion && (q.target != target || !IsSurface(realm))) continue;
            if (kind == QuestKind::Gather && q.target != target) continue;
            const int need = std::getenv("REALMS_QUEST_EASY") ? std::min<int>(q.count, 2) : q.count; // (a test: two of anything will do)
            held.count = std::uint16_t(std::min<int>(need, held.count + amount));
            changed = true;
            if (held.count >= need) {
                held.state = QuestState::Ready;
                Tell(p, std::format("Quest done: {}. Go back to {} for your reward.", q.name, QuestGiver(q.zone)));
            }
        }
        if (changed) SendQuests(p), SaveQuests(p);
    }

    void OnQuest(Player& p, int id, QuestOp op) {
        if (id < 0 || id >= QuestCount() || p.battle) return;
        const QuestDef& q = Quest(id);
        auto& held = p.quests[std::size_t(id)];
        const bool byGiver = p.realm == m_home && p.inside == Place::World && glm::distance(p.state.pos, m_zone.Giver()) < kGiverRange + 1.0f;
        if (op == QuestOp::Accept) {
            if (held.state != QuestState::Open || q.zone != m_home || !byGiver) return;
            if (p.progress.level < q.minLevel) return Notice(p, std::format("{} needs you to be level {} first.", q.name, q.minLevel));
            int active = 0;
            for (const auto& h : p.quests) active += h.state == QuestState::Active || h.state == QuestState::Ready;
            if (active >= kQuestsActive) return Notice(p, std::format("You can only carry {} quests at a time.", kQuestsActive));
            held = {QuestState::Active, 0};
            Tell(p, std::format("New quest: {} - {}.", q.name, QuestGoal(q)));
        } else if (op == QuestOp::Claim) {
            if (held.state != QuestState::Ready || q.zone != m_home || !byGiver) return;
            held.state = QuestState::Done;
            p.gear.gold += q.gold;
            p.potions = std::uint8_t(std::min(int(kPotionsMax), p.potions + q.potions));
            std::vector<std::uint8_t> got;
            if (q.item) {
                if (int(p.gear.bag.size()) < kBagMax) p.gear.bag.push_back(q.item), got.push_back(q.item);
                else p.gear.gold += std::uint32_t(Item(q.item)->value);
            }
            const int levels = GainXp(p.progress, q.xp);
            if (levels) p.hp = MaxHp(p);
            SendInventory(p, q.gold, got);
            SendProgress(p, q.xp, levels);
            if (levels) {
                Broadcast(Info(p));
                ServerChat(std::format("{} reached level {}!", p.name, p.progress.level));
            }
            Tell(p, std::format("{}: \"Well done.\" (+{} gold, +{} experience{})", QuestGiver(q.zone), q.gold, q.xp,
                                q.item ? std::string(", ") + Item(q.item)->name : std::string()));
            ++m_questsDone;
            SaveProgress(p);
        } else if (op == QuestOp::Abandon) {
            if (held.state != QuestState::Active) return;
            held = {};
        } else {
            return;
        }
        SendQuests(p);
        SaveQuests(p);
    }

    // The shelves: what's for sale here now. (Restocked every hour: Restock.)
    void SendShop(Player& p) {
        Writer w(Msg::Shop);
        const std::uint32_t now = std::uint32_t(std::time(nullptr));
        w.U32(kShopRestockSeconds - now % kShopRestockSeconds);
        w.U8(std::uint8_t(m_stock.size()));
        for (std::uint8_t id : m_stock) w.U8(id);
        Send(p.peer, w, true);
    }

    void Restock() {
        const std::uint32_t restock = std::uint32_t(std::time(nullptr)) / kShopRestockSeconds;
        if (restock == m_restock && !m_stock.empty()) return;
        m_restock = restock;
        m_stock = ShopStock(m_home, restock);
        for (auto& [peer, p] : m_players)
            if (p->joined && p->inside == Place::Shop) SendShop(*p), Tell(*p, "The shopkeeper puts out new stock.");
    }

    void SendWhere(Player& p) {
        Writer w(Msg::Where);
        w.U8(std::uint8_t(p.inside));
        Send(p.peer, w, true);
    }

    void SendNodes(Player& p) { // which resource nodes are gathered out right now
        Writer w(Msg::Nodes);
        w.U16(std::uint16_t(m_nodeTimer.size()));
        for (std::size_t i = 0; i < m_nodeTimer.size(); i += 8) {
            std::uint8_t bits = 0;
            for (std::size_t k = 0; k < 8 && i + k < m_nodeTimer.size(); ++k)
                if (m_nodeTimer[i + k] > 0.0f) bits = std::uint8_t(bits | (1 << k));
            w.U8(bits);
        }
        Send(p.peer, w, true);
    }

    void UpdateNodes() { // gathered nodes grow back
        for (std::size_t i = 0; i < m_nodeTimer.size(); ++i) {
            if (m_nodeTimer[i] <= 0.0f) continue;
            if ((m_nodeTimer[i] -= kTickDt) > 0.0f) continue;
            m_nodeTimer[i] = 0.0f;
            Writer w(Msg::NodeState);
            w.U16(std::uint16_t(i));
            w.U8(1);
            Broadcast(w);
        }
    }

    void SendInventory(Player& p, int goldFound, const std::vector<std::uint8_t>& found, const std::uint8_t* foundMats = nullptr) {
        Writer w(Msg::Inventory);
        w.U32(p.gear.gold);
        for (std::uint8_t id : p.gear.equipped) w.U8(id);
        w.U8(std::uint8_t(p.gear.bag.size()));
        for (std::uint8_t id : p.gear.bag) w.U8(id);
        w.U16(std::uint16_t(std::clamp(goldFound, 0, 65535)));
        w.U8(std::uint8_t(found.size()));
        for (std::uint8_t id : found) w.U8(id);
        for (std::uint16_t n : p.gear.mats) w.U16(n);
        w.U8(p.gear.tools);
        for (int m = 0; m < int(Mat::Count); ++m) w.U8(foundMats ? foundMats[m] : 0);
        Send(p.peer, w, true);
    }

    void SendProgress(Player& p, int gained, int levels) {
        Writer w(Msg::Progress);
        w.U8(p.progress.level);
        w.U32(p.progress.xp);
        w.U32(XpForNext(p.progress.level));
        w.U8(p.progress.points);
        for (std::uint8_t s : p.progress.spent) w.U8(s);
        w.U16(std::uint16_t(std::clamp(gained, 0, 65535)));
        w.U8(std::uint8_t(levels));
        w.U16(std::uint16_t(std::clamp(p.hp, 0, 65535)));
        w.U16(std::uint16_t(MaxHp(p)));
        w.U8(p.potions);
        for (std::uint8_t a : p.progress.ability) w.U8(a);
        w.U8(p.progress.asi);
        Send(p.peer, w, true);
    }

    void Tell(Player& p, const std::string& text) { // a server line in one player's chat
        Send(p.peer, ChatLine(ChatChannel::System, 0, "", text), true);
    }

    Player* FindByName(std::string_view name) {
        const auto same = [](std::string_view a, std::string_view b) {
            return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y)); });
        };
        for (auto& [peer, p] : m_players)
            if (p->joined && same(p->name, name)) return p.get();
        return nullptr;
    }

    // ======================================================================================
    // Parties
    // ======================================================================================
    Party* PartyOf(const Player& p) {
        auto it = m_parties.find(p.party);
        return p.party && it != m_parties.end() ? &it->second : nullptr;
    }
    bool SameParty(const Player& a, const Player& b) const { return a.party && a.party == b.party; }
    const Battle* FindBattle(std::uint16_t id) const {
        for (const Battle& b : m_battles)
            if (b.id == id) return &b;
        return nullptr;
    }

    void OnPartyAct(Player& p, PartyAction action, const std::string& name) {
        Party* party = PartyOf(p);
        switch (action) {
            case PartyAction::Invite: {
                Player* them = FindByName(name);
                if (!them) return Tell(p, std::format("No hero called {} is in the realm.", name));
                if (them == &p) return Tell(p, "You're already in your own company.");
                if (them->party && them->party == p.party) return Tell(p, std::format("{} is already in your party.", them->name));
                if (them->party) return Tell(p, std::format("{} is already in a party.", them->name));
                if (party && int(party->members.size()) >= kPartyMax) return Tell(p, std::format("A party holds {} heroes.", kPartyMax));
                if (party && party->leader != p.id) return Tell(p, "Only the party's leader can invite.");
                them->invitedTo = p.party, them->invitedBy = p.id, them->inviteLeft = kInviteSeconds;
                Writer w(Msg::PartyInvite);
                w.U16(p.id);
                w.Str(p.name, kNameMax);
                Send(them->peer, w, true);
                return Tell(p, std::format("You invited {} to your party.", them->name));
            }
            case PartyAction::Accept: {
                if (p.inviteLeft <= 0.0f) return Tell(p, "That invitation has run out.");
                p.inviteLeft = 0.0f;
                Player* inviter = FindPlayer(p.invitedBy);
                if (!inviter) return Tell(p, "Whoever invited you has left the realm.");
                if (p.party) LeaveParty(p, false);
                Party* theirs = PartyOf(*inviter);
                if (!theirs) { // a new party: the inviter leads it
                    const std::uint16_t id = ++m_nextParty ? m_nextParty : ++m_nextParty;
                    theirs = &m_parties[id];
                    theirs->id = id, theirs->leader = inviter->id, theirs->members = {inviter->id};
                    inviter->party = id;
                }
                if (int(theirs->members.size()) >= kPartyMax) return Tell(p, "That party is full now.");
                theirs->members.push_back(p.id);
                p.party = theirs->id;
                for (std::uint16_t id : theirs->members)
                    if (Player* m = FindPlayer(id)) Tell(*m, id == p.id ? std::format("You joined {}'s party.", inviter->name) : std::format("{} joined the party.", p.name));
                return SendParty(*theirs);
            }
            case PartyAction::Decline: {
                if (p.inviteLeft <= 0.0f) return;
                p.inviteLeft = 0.0f;
                if (Player* inviter = FindPlayer(p.invitedBy)) Tell(*inviter, std::format("{} turned down your invitation.", p.name));
                return;
            }
            case PartyAction::Leave: return LeaveParty(p, true);
            case PartyAction::Kick:
            case PartyAction::Lead: {
                if (!party) return Tell(p, "You're not in a party.");
                if (party->leader != p.id) return Tell(p, "Only the party's leader can do that.");
                Player* them = FindByName(name);
                if (!them || them->party != party->id || them == &p) return Tell(p, std::format("{} isn't in your party.", name));
                if (action == PartyAction::Kick) {
                    Tell(*them, "You were removed from the party.");
                    return LeaveParty(*them, true);
                }
                party->leader = them->id;
                for (std::uint16_t id : party->members)
                    if (Player* m = FindPlayer(id)) Tell(*m, std::format("{} leads the party now.", them->name));
                return SendParty(*party);
            }
        }
    }

    void LeaveParty(Player& p, bool say) {
        Party* party = PartyOf(p);
        p.party = 0;
        Writer none(Msg::Party);
        none.U16(0);
        none.U8(0);
        Send(p.peer, none, true);
        if (!party) return;
        std::erase(party->members, p.id);
        if (say) Tell(p, "You left the party.");
        if (party->members.size() <= 1) { // a party of one is no party
            for (std::uint16_t id : party->members)
                if (Player* m = FindPlayer(id)) {
                    m->party = 0;
                    Send(m->peer, none, true);
                    Tell(*m, std::format("{} left; the party is over.", p.name));
                }
            m_parties.erase(party->id);
            return;
        }
        if (party->leader == p.id) party->leader = party->members.front();
        for (std::uint16_t id : party->members)
            if (Player* m = FindPlayer(id)) Tell(*m, std::format("{} left the party.", p.name));
        SendParty(*party);
    }

    void SendParty(const Party& party) {
        Writer w(Msg::Party);
        w.U16(party.leader);
        std::vector<Player*> members;
        for (std::uint16_t id : party.members)
            if (Player* m = FindPlayer(id)) members.push_back(m);
        w.U8(std::uint8_t(members.size()));
        for (Player* m : members) {
            int hp = m->hp, maxHp = MaxHp(*m);
            if (const Battle* b = m->battle ? FindBattle(m->battle) : nullptr) // (in a fight: as it stands)
                for (const BattleUnit& u : b->units)
                    if (u.side == kHeroes && u.id == m->id) hp = u.alive ? u.hp : 0, maxHp = u.maxHp;
            w.U16(m->id);
            w.Str(m->name, kNameMax);
            w.U8(std::uint8_t(m->cls));
            w.U8(m->progress.level);
            w.I16(std::int16_t(std::clamp(hp, 0, 32767)));
            w.I16(std::int16_t(std::clamp(maxHp, 1, 32767)));
            w.Pos(m->state.pos.x);
            w.Pos(m->state.pos.y);
            w.U8(std::uint8_t(m->realm));
            w.U16(m->battle);
        }
        for (Player* m : members) Send(m->peer, w, true);
    }

    // ======================================================================================
    // Monsters
    // ======================================================================================
    void PlaceCamps() {
        // Camps in the wilds: well away from town, spread apart, every one reachable on foot.
        Rng rng{0xC0FFEEu};
        std::vector<HexCoord> candidates;
        for (const HexCoord& h : m_zone.WalkableHexes()) {
            const Region r = m_zone.RegionAt(h);
            if (r == Region::Town || r == Region::Mountains || r == Region::Frostwall) continue;
            if (glm::distance(m_zone.HexCenter(h), m_zone.TownSquare()) < 34.0f) continue;
            candidates.push_back(h);
        }
        for (int attempt = 0; attempt < 2000 && m_groups.size() < 32 && !candidates.empty(); ++attempt) {
            const glm::vec2 p = m_zone.WalkPoint(candidates[std::size_t(rng.Int(int(candidates.size())))]);
            bool spaced = true;
            for (const Group& g : m_groups) spaced &= glm::distance(g.home, p) > 30.0f;
            if (!spaced) continue;
            Group g;
            g.index = int(m_groups.size());
            g.home = p;
            g.realm = m_home;
            const int rings = int((glm::distance(p, m_zone.TownSquare()) - 34.0f) / 18.0f);
            const int kings = m_zone.RegionAt(p) == Region::Ruins ? 2 : 0; // (the witch's own, the kings' guard: tougher)
            g.level = m_home == Realm::Sunscar ? std::clamp(10 + rings / 2 + kings, 10, 14)
                    : m_home == Realm::Darkwood ? std::clamp(5 + rings / 2 + kings, 5, 10)
                                                : std::clamp(1 + rings, 1, 5);
            m_groups.push_back(g);
        }
        // The dungeon below: a band in each hall, tougher the deeper it lies, and the boss's in the last
        // (the crypt: levels 3 to 5, the Bone King 6; the Rootdeep: 6 to 9, the Hollow Witch 10; the Buried Tomb:
        // 11 to 15, the Sun King 15).
        for (std::size_t i = 0; i <= m_under.Camps().size(); ++i) {
            Group g;
            g.index = int(m_groups.size());
            g.realm = Below(m_home);
            g.boss = i == m_under.Camps().size();
            g.home = g.boss ? m_under.BossHall() : m_under.Camps()[i];
            g.level = m_home == Realm::Sunscar ? (g.boss ? 15 : std::min(15, 11 + int(i) * 3 / 4))
                    : m_home == Realm::Darkwood ? (g.boss ? 10 : 6 + int(i) * 3 / 4) : std::min(6, 3 + int(i));
            m_groups.push_back(g);
        }
        for (Group& g : m_groups) Spawn(g);
        { // the world boss's ground: on the way from town to the dungeon, clear of the camps
            const glm::vec2 want = glm::mix(m_zone.TownSquare(), m_zone.Gate(), 0.55f);
            float best = 1e9f;
            for (const HexCoord h : m_zone.WalkableHexes()) {
                const glm::vec2 c = m_zone.HexCenter(h);
                const Region r = m_zone.RegionAt(c);
                if (r == Region::Town || r == Region::Mountains || r == Region::Frostwall) continue;
                bool clear = true;
                for (const Group& other : m_groups) clear &= other.realm != m_home || glm::distance(other.home, c) > 22.0f;
                const float d = glm::distance(c, want) + (clear ? 0.0f : 60.0f);
                if (d < best) best = d, m_wb.site = m_zone.WalkPoint(h);
            }
            Group g;
            g.index = int(m_groups.size());
            g.home = g.centre = g.target = m_wb.site;
            g.realm = m_home;
            g.world = true;
            g.level = m_home == Realm::Sunscar ? 15 : m_home == Realm::Darkwood ? 11 : 6;
            m_wb.group = g.index;
            m_groups.push_back(g);
        }
    }

    void Spawn(Group& g) {
        Rng rng{0x9E3779B9u ^ std::uint32_t(g.index * 7919 + m_tick)};
        const Zone& zone = ZoneOf(g.realm);
        const bool ruins = zone.RegionAt(g.home) == Region::Ruins || !IsSurface(g.realm);
        const int n = g.boss ? 3 : 2 + rng.Int(3); // 2 to 4
        const bool champion = rng.Float() < (g.level >= 2 ? kEliteGroupChance : kEliteGroupChance * 0.4f) || std::getenv("REALMS_ALL_ELITE"); // an elite leads this band (the variable: a test)
        const bool crowned = g.boss;
        // The Darkwood's beasts: wolf packs roam its woods and glades, spiders nest by the bog and the Hanged Oak
        // (the skeletons keep to the Witch's Hollow).
        MonsterKind beasts = MonsterKind::Warrior; // (Warrior: skeletons, as everywhere else)
        if (g.realm == Realm::Darkwood && !ruins) {
            const Region r = zone.RegionAt(g.home);
            const float roll = rng.Float();
            if (r == Region::Lake || r == Region::Farms) beasts = roll < 0.7f ? MonsterKind::Spider : MonsterKind::Warrior;
            else beasts = roll < 0.55f ? MonsterKind::Wolf : roll < 0.7f ? MonsterKind::Spider : MonsterKind::Warrior;
        }
        // The Sunscar's: scorpions under the dunes and round the water, mummies with the kings' dead; mixed bands.
        float scorpions = 0.0f, mummies = 0.0f; // the chance of each member being one
        if (g.realm == Realm::Sunscar) {
            const Region r = zone.RegionAt(g.home);
            const float roll = rng.Float();
            if (r == Region::Ruins) mummies = 0.6f;
            else if (r == Region::Forest) scorpions = roll < 0.8f ? 1.0f : 0.3f;                   // the Dune Sea: nests
            else if (r == Region::Lake || r == Region::Farms) scorpions = roll < 0.5f ? 1.0f : 0.35f; // the water, the Bone Fields
            else if (roll < 0.35f) scorpions = 1.0f;
            else if (roll < 0.65f) mummies = 0.7f;
            else scorpions = 0.25f;
        } else if (g.realm == Realm::Tomb) {
            mummies = crowned ? 1.0f : 0.5f;
        }
        if (const char* only = std::getenv("REALMS_BEASTS"); only && IsSurface(g.realm) && !g.boss) { // (a test: every camp wolves, spiders, scorpions or mummies)
            const std::string o = only;
            beasts = o == "spider" ? MonsterKind::Spider : o == "scorpion" ? MonsterKind::Scorpion : o == "mummy" ? MonsterKind::Mummy : MonsterKind::Wolf;
        }
        g.members.clear();
        for (int i = 0; i < n; ++i) {
            Monster m;
            m.id = m_nextMonsterId++;
            if (m_nextMonsterId == 0) m_nextMonsterId = 1;
            m.kind = i == 0 ? (crowned && g.realm == Realm::Rootdeep ? MonsterKind::Mage : MonsterKind::Warrior) : (ruins && i == 1) ? MonsterKind::Mage : MonsterKind(rng.Int(kSkeletonKinds));
            if (beasts != MonsterKind::Warrior) m.kind = beasts; // a wolf pack, a spiders' nest
            else if (g.realm == Realm::Rootdeep && !crowned && i > 0 && rng.Float() < 0.45f) m.kind = MonsterKind::Spider; // (spiders among the roots)
            else if (scorpions > 0.0f && rng.Float() < scorpions) m.kind = MonsterKind::Scorpion;
            else if (mummies > 0.0f && (rng.Float() < mummies || (crowned && i == 0))) m.kind = MonsterKind::Mummy; // (the Sun King: the first of the mummies)
            const float a = float(i) / float(n) * 6.2831853f + 0.4f;
            m.offset = i == 0 ? glm::vec2(0.0f) : glm::vec2(std::cos(a), std::sin(a)) * 1.5f;
            m.pos = zone.Resolve(g.home + m.offset, kMonsterRadius);
            m.yaw = rng.Float() * 6.28f;
            m.elite = i == 0 && champion && !crowned;
            m.boss = i == 0 && crowned;
            g.members.push_back(m);
        }
        g.centre = g.target = g.home;
        g.alive = true;
        g.battle = 0;
        g.chasing = 0;
        g.pause = 1.0f + rng.Float() * 3.0f;
    }

    // ======================================================================================
    // The world boss: now and then a giant rises, warned of five minutes ahead. Its wounds stay from fight to
    // fight; everyone who hurt it shares its hoard when it falls. Unbeaten, it leaves after 40 minutes.
    // ======================================================================================
public:
    void SetBossHours(double hours) {
        m_bossHours = hours;
        const char* soon = std::getenv("REALMS_BOSS_SOON"); // (a test: the first warning in this many seconds)
        m_wb.timer = soon ? float(std::atof(soon)) : float(hours * 3600.0 * 0.5);
        if (hours > 0.0 || soon) Log(std::format("{} will stir in about {} minutes, then every {} hours", WorldBossName(m_home), int(m_wb.timer / 60.0f), hours));
    }

private:
    int WorldBossPool() const { return m_home == Realm::Sunscar ? 12000 : m_home == Realm::Darkwood ? 6000 : 2400; }

    Writer WorldBossMessage() const {
        Writer w(Msg::WorldBoss);
        w.U8(std::uint8_t(m_wb.phase));
        const Group& g = m_groups[std::size_t(m_wb.group)];
        const glm::vec2 at = m_wb.phase == 2 && !g.members.empty() ? g.members.front().pos : m_wb.site;
        w.F32(at.x);
        w.F32(at.y);
        w.U16(std::uint16_t(std::clamp(m_wb.timer, 0.0f, 65535.0f)));
        w.U16(std::uint16_t(std::clamp(m_wb.hp, 0, 65535)));
        w.U16(std::uint16_t(std::clamp(m_wb.maxHp, 0, 65535)));
        int fighting = 0;
        for (const Battle& b : m_battles)
            if (b.group == m_wb.group) fighting += int(b.players.size());
        w.U8(std::uint8_t(fighting));
        return w;
    }

    void WarnWorldBoss(float seconds) {
        m_wb.phase = 1;
        m_wb.timer = seconds;
        m_wb.broadcast = 0.0f;
        ServerChat(std::format("The ground trembles near {}... {} will rise there in {}!", RegionName(m_zone.RegionAt(m_wb.site), m_home),
                               WorldBossName(m_home), seconds >= 120.0f ? std::format("{} minutes", int(seconds / 60.0f)) : std::format("{} seconds", int(seconds))));
        Log(std::format("{} will rise in {} seconds", WorldBossName(m_home), int(seconds)));
    }

    void RiseWorldBoss() {
        Group& g = m_groups[std::size_t(m_wb.group)];
        if (g.battle) return;
        Rng rng{0x51ED270Bu ^ std::uint32_t(m_tick)};
        m_wb.phase = 2;
        m_wb.timer = 40.0f * 60.0f;
        m_wb.maxHp = m_wb.hp = WorldBossPool();
        m_wb.dealt.clear();
        m_wb.broadcast = 0.0f;
        const Zone& zone = ZoneOf(g.realm);
        g.members.clear();
        for (int i = 0; i < 4; ++i) { // the giant, and three of the zone's own at its side
            Monster m;
            m.id = m_nextMonsterId++;
            if (m_nextMonsterId == 0) m_nextMonsterId = 1;
            if (i == 0) m.kind = WorldBossKind(m_home), m.giant = true;
            else if (m_home == Realm::Darkwood) m.kind = MonsterKind::Wolf;
            else if (m_home == Realm::Sunscar) m.kind = rng.Int(2) ? MonsterKind::Scorpion : MonsterKind::Mummy;
            else m.kind = MonsterKind(rng.Int(kSkeletonKinds));
            const float a = float(i) / 3.0f * 6.2831853f + 0.4f;
            m.offset = i == 0 ? glm::vec2(0.0f) : glm::vec2(std::cos(a), std::sin(a)) * 2.4f;
            m.pos = zone.Resolve(g.home + m.offset, kMonsterRadius);
            m.yaw = rng.Float() * 6.28f;
            g.members.push_back(m);
        }
        g.centre = g.target = g.home;
        g.alive = true;
        g.battle = 0;
        g.chasing = 0;
        g.pause = 2.0f;
        ServerChat(std::format("{} has risen near {}! Every hero is needed: its wounds stay from one fight to the next, and all who hurt it share its hoard.",
                               WorldBossName(m_home), RegionName(m_zone.RegionAt(m_wb.site), m_home)));
        Log(std::format("{} rose ({} health)", WorldBossName(m_home), m_wb.maxHp));
    }

    void UpdateWorldBoss() {
        if (m_wb.group < 0) return;
        Group& g = m_groups[std::size_t(m_wb.group)];
        m_wb.timer -= kTickDt;
        if (m_wb.phase == 0 && m_bossHours > 0.0 && m_wb.timer <= 0.0f) WarnWorldBoss(300.0f);
        else if (m_wb.phase == 1 && m_wb.timer <= 0.0f) RiseWorldBoss();
        else if (m_wb.phase == 2 && m_wb.timer <= 0.0f && !g.battle) { // unbeaten: it leaves
            ServerChat(std::format("{} sinks back into the earth, unbeaten ({}% of its health left). It will be back.", WorldBossName(m_home),
                                   m_wb.maxHp ? m_wb.hp * 100 / m_wb.maxHp : 0));
            Log(std::format("{} left unbeaten", WorldBossName(m_home)));
            g.alive = false;
            g.members.clear();
            m_wb.phase = 0;
            m_wb.timer = float(std::max(0.25, m_bossHours) * 3600.0);
            m_wb.broadcast = 0.0f;
            BroadcastIn(m_home, WorldBossMessage());
        }
        if (m_wb.phase && (m_wb.broadcast -= kTickDt) <= 0.0f) {
            m_wb.broadcast = 2.0f;
            BroadcastIn(m_home, WorldBossMessage());
        }
    }

    // It fell: everyone still here who hurt it gets a share (gold, experience, Ember Cores and a piece of gear; the
    // hero who did the most harm, more gold and a rare piece).
    void WorldBossFelled() {
        const int tier = m_home == Realm::Sunscar ? 2 : m_home == Realm::Darkwood ? 1 : 0;
        static const int golds[] = {150, 400, 800}, xps[] = {400, 1500, 3000}, embers[] = {2, 3, 4};
        std::int64_t top = 0;
        int topHarm = -1;
        std::string topName;
        for (const auto& [hero, d] : m_wb.dealt)
            if (d.second > topHarm) top = hero, topHarm = d.second, topName = d.first;
        int rewarded = 0;
        for (auto& [peer, p] : m_players) {
            const auto it = m_wb.dealt.find(p->heroId);
            if (!p->joined || it == m_wb.dealt.end() || it->second.second <= 0) continue;
            const bool best = p->heroId == top;
            const bool rare = best || m_lootRng.Float() < 0.2f;
            std::vector<std::uint8_t> pool, kept;
            for (int id = 1; id <= ItemCount(); ++id) {
                const ItemDef* item = Item(std::uint8_t(id));
                if (item->rarity == (rare ? Rarity::Rare : Rarity::Uncommon) && (!rare || item->slot != ItemSlot::Head) && (m_home == Realm::Sunscar || !DesertItem(std::uint8_t(id))))
                    pool.push_back(std::uint8_t(id));
            }
            int gold = golds[tier] * (best ? 3 : 2) / 2;
            if (!pool.empty()) {
                const std::uint8_t item = pool[std::size_t(m_lootRng.Int(int(pool.size())))];
                if (int(p->gear.bag.size()) < kBagMax) p->gear.bag.push_back(item), kept.push_back(item);
                else gold += Item(item)->value;
            }
            std::array<std::uint8_t, std::size_t(Mat::Count)> mats{};
            mats[std::size_t(Mat::Ember)] = std::uint8_t(embers[tier]);
            p->gear.gold += std::uint32_t(gold);
            p->gear.mats[std::size_t(Mat::Ember)] = std::uint16_t(std::min(999, p->gear.mats[std::size_t(Mat::Ember)] + embers[tier]));
            SendInventory(*p, gold, kept, mats.data());
            const int levels = GainXp(p->progress, xps[tier]);
            if (levels) p->hp = MaxHp(*p);
            SendProgress(*p, xps[tier], levels);
            SaveProgress(*p);
            Tell(*p, best ? std::format("You did the most harm to {} ({}): the best of its hoard is yours.", WorldBossName(m_home), it->second.second)
                          : std::format("Your share of {}'s hoard (you did {} harm).", WorldBossName(m_home), it->second.second));
            ++rewarded;
        }
        ServerChat(std::format("{} has fallen! {} {} share its hoard. The most harm: {} ({}).", WorldBossName(m_home), rewarded, rewarded == 1 ? "hero" : "heroes",
                               topName.empty() ? std::string("nobody") : topName, std::max(0, topHarm)));
        Log(std::format("{} felled; {} heroes rewarded; most harm {} ({})", WorldBossName(m_home), rewarded, topName, topHarm));
        m_wb.phase = 0;
        m_wb.hp = 0;
        m_wb.dealt.clear();
        m_wb.timer = float(std::max(0.25, m_bossHours) * 3600.0);
        Group& g = m_groups[std::size_t(m_wb.group)];
        g.members.clear();
        BroadcastIn(m_home, WorldBossMessage());
    }

    // Keeps anything that isn't part of a battle out of the bubbles.
    glm::vec2 OutsideBubbles(glm::vec2 p, float radius, Realm realm) const {
        for (const Battle& b : m_battles) {
            if (b.realm != realm) continue;
            const glm::vec2 d = p - b.centre;
            const float min = kBubbleRadius + radius + 0.3f;
            const float len = glm::length(d);
            if (len < min) p = b.centre + (len > 1e-3f ? d / len : glm::vec2(1, 0)) * min;
        }
        return p;
    }

    bool CanEngage(const Player& p) const { return p.joined && p.battle == 0 && p.safe <= 0.0f && p.inside == Place::World; }

    void UpdateGroups() {
        for (Group& g : m_groups) {
            if (!g.alive) {
                if (!g.world && (g.respawn -= kTickDt) <= 0.0f) Spawn(g);
                continue;
            }
            if (g.battle) {
                for (Monster& m : g.members) m.speed = 0.0f;
                continue;
            }
            // Look for someone to chase: the nearest player who can be engaged, while near home.
            Player* prey = nullptr;
            float best = kAggroRange * (Night() && IsSurface(g.realm) ? 1.4f : 1.0f); // (they see further at night)
            if (glm::distance(g.centre, g.home) < kLeashRange)
                for (auto& [peer, p] : m_players)
                    if (CanEngage(*p) && p->realm == g.realm) {
                        const float d = glm::distance(p->state.pos, g.centre);
                        if (d < best) best = d, prey = p.get();
                    }
            float speed = kMonsterWalk;
            if (prey) {
                g.chasing = prey->id;
                g.target = prey->state.pos;
                g.pause = 0.0f;
                speed = g.world ? kMonsterWalk * 1.2f // (a giant: slow, but it comes)
                                : kMonsterChase * (!g.members.empty() && g.members[0].kind == MonsterKind::Wolf ? 1.3f : 1.0f); // (wolves: nearly as fast as you)
            } else {
                if (g.chasing) { // lost them: wander back home
                    g.chasing = 0;
                    g.target = g.home;
                    g.pause = 1.5f;
                }
                g.retarget -= kTickDt;
                if (g.pause > 0.0f) {
                    g.pause -= kTickDt;
                    speed = 0.0f;
                } else if (glm::distance(g.centre, g.target) < 0.8f || g.retarget <= 0.0f) {
                    Rng rng{std::uint32_t(m_tick * 2654435761u) ^ std::uint32_t(g.index * 97 + 13)};
                    const float a = rng.Float() * 6.2831853f, r = 3.0f + rng.Float() * 9.0f;
                    g.target = ZoneOf(g.realm).Resolve(g.home + glm::vec2(std::cos(a), std::sin(a)) * r, 0.8f);
                    g.pause = 1.0f + rng.Float() * 3.5f;
                    g.retarget = 12.0f;
                    speed = 0.0f;
                }
            }
            // The group's centre walks to the target; each member keeps its place around it.
            glm::vec2 dir = g.target - g.centre;
            const float len = glm::length(dir);
            if (speed > 0.0f && len > 0.05f) {
                dir /= len;
                const glm::vec2 before = g.centre;
                g.centre = OutsideBubbles(ZoneOf(g.realm).Resolve(g.centre + dir * std::min(len, speed * kTickDt), 0.6f), 0.6f, g.realm);
                if (glm::distance(before, g.centre) < speed * kTickDt * 0.2f) g.retarget = 0.0f; // blocked: pick elsewhere
            }
            for (Monster& m : g.members) {
                const glm::vec2 want = g.centre + m.offset - m.pos;
                const float wl = glm::length(want);
                const glm::vec2 before = m.pos;
                if (wl > 0.05f) {
                    const float step = std::min(wl, std::max(speed, kMonsterWalk) * 1.3f * kTickDt);
                    m.pos = OutsideBubbles(ZoneOf(g.realm).Resolve(m.pos + want / wl * step, kMonsterRadius), kMonsterRadius, g.realm);
                }
                const glm::vec2 moved = m.pos - before;
                m.speed = glm::length(moved) / kTickDt;
                if (m.speed > 0.2f) m.yaw = std::atan2(-moved.x, -moved.y);
            }
            // Contact: whoever touches a member starts a battle.
            for (auto& [peer, p] : m_players) {
                if (!CanEngage(*p) || p->realm != g.realm) continue;
                for (const Monster& m : g.members)
                    if (glm::distance(m.pos, p->state.pos) < kContactRange + kMonsterRadius + kPlayerRadius) {
                        StartBattle(g, *p);
                        break;
                    }
                if (g.battle) break;
            }
        }
    }

    // ======================================================================================
    // Battles: a bubble in the world, a turn-based tactics fight inside it
    // ======================================================================================
    Writer StartMessage(const Battle& b) {
        Writer w(Msg::BattleStart);
        w.U16(b.id);
        w.F32(b.centre.x);
        w.F32(b.centre.y);
        w.F32(kBubbleRadius);
        w.U8(std::uint8_t(b.units.size()));
        for (const BattleUnit& u : b.units) {
            w.U8(u.side);
            w.U16(u.id);
        }
        return w;
    }

    void SendBattle(const Battle& b, const Writer& w) { // to its fighters only
        for (std::uint16_t id : b.players)
            if (Player* p = FindPlayer(id)) Send(p->peer, w, true);
    }
    void SendTurn(const Battle& b) {
        std::vector<UnitKey> order;
        for (int k : rules::Preview(b.units, rules::Find(b.units, b.turn.side, b.turn.id), 10))
            order.push_back({b.units[std::size_t(k)].side, b.units[std::size_t(k)].id});
        const int who = rules::Find(b.units, b.turn.side, b.turn.id);
        SendBattle(b, wire::Turn(b.id, b.turn, b.turnLeft, b.moved, b.acted, order, who >= 0 ? b.units[std::size_t(who)].cool : std::array<std::uint8_t, 3>{}));
    }

    Monster* FindMonster(Battle& b, std::uint16_t id) {
        for (Monster& m : m_groups[std::size_t(b.group)].members)
            if (m.id == id) return &m;
        return nullptr;
    }

    // The world shows fighters where their units stand.
    void SyncWorld(Battle& b, const BattleUnit& u) {
        const glm::vec2 pos = b.field.TileCentre(u.i, u.j);
        if (u.side == kHeroes) {
            if (Player* p = FindPlayer(u.id)) p->state.pos = pos, p->state.yaw = FacingYaw(u.facing), p->state.speed = 0.0f;
        } else if (Monster* m = FindMonster(b, u.id)) {
            m->pos = pos, m->yaw = FacingYaw(u.facing), m->speed = 0.0f;
        }
    }

    // The free floor tile nearest to `from` (-1: the field is full).
    int FreeTile(const Battle& b, glm::vec2 from) const {
        int best = -1;
        float bestD = 1e9f;
        for (int k = 0; k < rules::kTiles; ++k) {
            const int i = k % BattleField::kSize, j = k / BattleField::kSize;
            if (!b.field.IsFloor(i, j) || rules::UnitAt(b.units, k) >= 0) continue;
            const float d = glm::distance(b.field.TileCentre(i, j), from);
            if (d < bestD) bestD = d, best = k;
        }
        return best;
    }

    bool AddUnit(Battle& b, BattleUnit u, glm::vec2 from) {
        const int tile = FreeTile(b, from);
        if (tile < 0) return false;
        u.i = std::int8_t(tile % BattleField::kSize);
        u.j = std::int8_t(tile / BattleField::kSize);
        b.units.push_back(u);
        return true;
    }

    void FaceOff(Battle& b) { // everyone turns to the nearest enemy
        for (std::size_t k = 0; k < b.units.size(); ++k) {
            b.units[k].facing = std::uint8_t(rules::FaceNearestEnemy(b.units, int(k)));
            SyncWorld(b, b.units[k]);
        }
    }

    void StartBattle(Group& g, Player& trigger) {
        Battle b;
        b.id = m_nextBattleId++;
        if (m_nextBattleId == 0) m_nextBattleId = 1;
        b.group = g.index;
        // The bubble sits between the player and the group, nudged off other bubbles.
        b.realm = g.realm;
        b.centre = OutsideBubbles((g.centre + trigger.state.pos) * 0.5f, kBubbleRadius, g.realm);
        b.field = BattleField::Make(ZoneOf(g.realm), b.centre, b.id);
        g.battle = b.id;
        g.chasing = 0;
        // Two lines facing each other across the arena: heroes on their side, skeletons on theirs.
        glm::vec2 axis = trigger.state.pos - g.centre;
        axis = glm::length(axis) > 0.01f ? glm::normalize(axis) : glm::vec2(0.0f, 1.0f);
        b.heroSide = b.centre + axis * 4.5f; // nine tiles between the lines: a turn or two before blades meet
        const glm::vec2 foeSide = b.centre - axis * 4.5f;
        const int level = std::min(kMaxMonsterLevel, g.level + (Night() && IsSurface(g.realm) ? 1 : 0)); // (a level tougher at night)
        for (Monster& m : g.members) {
            BattleUnit u = BattleUnit::Make(kMonsters, m.id, std::uint8_t(m.kind));
            u.level = std::uint8_t(level);
            u.stats = MonsterStats(m.kind, level);
            if (m.elite) u.rank = 1, u.stats = EliteStats(u.stats);
            if (m.boss) u.rank = 2, u.stats = BossStats(u.stats);
            if (m.giant) u.rank = 3, u.stats = WorldBossStats(u.stats, m_wb.maxHp);
            u.hp = u.maxHp = std::int16_t(u.stats.hp);
            if (m.giant) u.hp = std::int16_t(std::max(1, m_wb.hp)); // (its wounds from the fights before)
            AddUnit(b, u, foeSide + (m.pos - g.centre) * 0.8f);
        }
        b.cap = g.world ? kWorldBossPlayers : kBattleMaxPlayers;
        m_battles.push_back(b);
        ++m_battlesStarted;
        Battle& added = m_battles.back();
        AddToBattle(added, trigger, false);
        for (auto& [peer, p] : m_players) // anyone already standing inside is pulled in too
            if (CanEngage(*p) && p->realm == added.realm && glm::distance(p->state.pos, added.centre) < kBubbleRadius) AddToBattle(added, *p, false);
        FaceOff(added);
        BroadcastIn(added.realm, StartMessage(added));
        SendBattle(added, wire::State(added.id, added.units));
        added.busy = 2.6f; // the fighters' screens swirl into the battle and the ground rises first
        {
            const MonsterKind lead = g.members.empty() ? MonsterKind::Warrior : g.members.back().kind;
            Log(std::format("Battle #{}: {} met {} level-{} {} ({} players inside)", added.id, trigger.name, g.members.size(), g.level,
                            lead == MonsterKind::Wolf ? "wolves" : lead == MonsterKind::Spider ? "spiders" : lead == MonsterKind::Scorpion ? "scorpions"
                            : lead == MonsterKind::Mummy ? "mummies" : "skeletons", added.players.size()));
        }
    }

    void AddToBattle(Battle& b, Player& p, bool announce) {
        // Onto a free tile: the first heroes on their side; a hero walking in, the tile nearest the way in.
        const glm::vec2 from = announce ? p.state.pos : b.heroSide + (p.state.pos - b.heroSide) * 0.3f;
        if (int(b.players.size()) >= b.cap) return; // full
        BattleUnit hero = BattleUnit::Make(kHeroes, p.id, std::uint8_t(p.cls));
        hero.level = p.progress.level;
        hero.stats = HeroStats(p.cls, p.progress, p.gear);
        hero.maxHp = std::int16_t(hero.stats.hp);
        ClampHealth(p);
        hero.hp = std::int16_t(p.hp); // as they are: no rest between battles
        hero.potions = p.potions;
        if (!AddUnit(b, hero, from)) return;
        p.battle = b.id;
        p.state.locked = true;
        b.players.push_back(p.id);
        SyncWorld(b, b.units.back());
        if (announce) { // slots into the turn order from zero charge
            b.units.back().facing = std::uint8_t(rules::FaceNearestEnemy(b.units, int(b.units.size()) - 1));
            SyncWorld(b, b.units.back());
            Writer w(Msg::BattleJoin);
            w.U16(b.id);
            w.U8(0);
            w.U16(p.id);
            Broadcast(w);
            SendBattle(b, wire::State(b.id, b.units));
            if (b.hasTurn) SendTurn(b);
            Log(std::format("Battle #{}: {} walked in ({} players inside)", b.id, p.name, b.players.size()));
        }
    }

    void LeaveBattle(Player& p) { // disconnected mid-fight
        if (!p.battle) return;
        for (Battle& b : m_battles) {
            if (b.id != p.battle) continue;
            CarryHealth(p, b);
            SaveProgress(p);
            std::erase(b.players, p.id);
            std::erase_if(b.units, [&](const BattleUnit& u) { return u.side == kHeroes && u.id == p.id; });
            if (b.hasTurn && b.turn == UnitKey{kHeroes, p.id}) b.hasTurn = false;
            SendBattle(b, wire::State(b.id, b.units));
        }
        p.battle = 0;
        p.state.locked = false;
    }

    Battle* BattleOf(const Player& p) {
        for (Battle& b : m_battles)
            if (b.id == p.battle) return &b;
        return nullptr;
    }

    // A walk: broken up wherever it steps out of an enemy's face, so the blow lands there and then.
    void DoMove(Battle& b, int self, int tile) {
        const std::vector<int> path = rules::PathTo(rules::Reachable(b.field, b.units, self), tile);
        if (path.empty()) return;
        b.moved = true;
        const UnitKey mover{b.units[std::size_t(self)].side, b.units[std::size_t(self)].id};
        std::size_t start = 0;
        for (const rules::Provoke& pv : rules::PathProvokes(b.field, b.units, self, path)) {
            if (std::size_t(pv.step) > start) b.script.push_back({Battle::Step::Walk, mover, std::vector<int>(path.begin() + std::ptrdiff_t(start), path.begin() + pv.step), {}});
            const BattleUnit& e = b.units[std::size_t(pv.unit)];
            b.script.push_back({Battle::Step::Swing, mover, {}, {e.side, e.id}});
            start = std::size_t(pv.step);
        }
        if (start < path.size()) b.script.push_back({Battle::Step::Walk, mover, std::vector<int>(path.begin() + std::ptrdiff_t(start), path.end()), {}});
        RunStep(b);
    }

    // The next piece of the script. Whoever is struck down stops there.
    void RunStep(Battle& b) {
        if (b.script.empty()) return;
        const Battle::Step step = b.script.front();
        b.script.pop_front();
        const int self = rules::Find(b.units, step.unit.side, step.unit.id);
        if (self < 0 || !b.units[std::size_t(self)].alive) { // (fell to a blow: the rest is off)
            b.script.clear();
            return;
        }
        BattleUnit& u = b.units[std::size_t(self)];
        if (step.kind == Battle::Step::Walk) {
            const int last = step.path.back(), from = step.path.size() > 1 ? step.path[step.path.size() - 2] : u.Tile();
            u.facing = std::uint8_t(FacingToward(last % BattleField::kSize - from % BattleField::kSize, last / BattleField::kSize - from / BattleField::kSize));
            u.i = std::int8_t(last % BattleField::kSize);
            u.j = std::int8_t(last / BattleField::kSize);
            b.busy = float(step.path.size()) * kMoveSecondsPerTile + 0.1f;
            SendBattle(b, wire::Moved(b.id, step.unit, u.facing, step.path));
            SyncWorld(b, u);
        } else if (step.kind == Battle::Step::Swing) {
            const int a = rules::Find(b.units, step.attacker.side, step.attacker.id);
            if (a < 0 || !b.units[std::size_t(a)].alive || !b.units[std::size_t(a)].reaction) return RunStep(b);
            b.units[std::size_t(a)].reaction = false;
            Strike(b, a, self, true);
            if (!b.units[std::size_t(self)].alive) b.script.clear();
        } else if (step.kind == Battle::Step::Flee) {
            if (Player* p = FindPlayer(step.unit.id)) Escape(*p, b);
        }
    }

    // One blow, with the dice. (Attacks and opportunity attacks both come here.)
    void Strike(Battle& b, int attacker, int target, bool opportunity, const SkillDef* skill = nullptr) {
        BattleUnit& a = b.units[std::size_t(attacker)];
        BattleUnit& t = b.units[std::size_t(target)];
        const int d20a = 1 + m_lootRng.Int(20), d20b = 1 + m_lootRng.Int(20);
        rules::Hit hit = skill ? rules::SkillStrike(b.field, a, t, *skill, d20a, d20b) : rules::Strike(b.field, a, a.i, a.j, t, d20a, d20b, opportunity);
        if (a.side == kMonsters && !(hit.flags & kHitMiss)) { // the beasts' ways
            const MonsterKind kind = MonsterKindOf(a.kind);
            if (kind == MonsterKind::Wolf) { // the pack: a third more when another wolf is at the target's side
                for (const BattleUnit& o : b.units)
                    if (&o != &a && o.alive && o.side == kMonsters && MonsterKindOf(o.kind) == MonsterKind::Wolf && std::abs(o.i - t.i) + std::abs(o.j - t.j) == 1) {
                        hit.damage = int(std::lround(float(hit.damage) * 1.33f));
                        if (hit.damage >= t.hp) hit.flags |= kHitKill;
                        break;
                    }
            }
            if (kind == MonsterKind::Spider && hit.damage < t.hp) t.ct = std::int16_t(std::max(-100, t.ct - 30)); // venom: slower to act
        }
        if (skill && !(hit.flags & kHitMiss) && hit.damage < t.hp) { // what the ability does besides the damage
            if (skill->effect == SkillEffect::Stun) t.ct = std::int16_t(std::min<int>(t.ct, -60));
            if (skill->effect == SkillEffect::Slow) t.ct = std::int16_t(std::max(-100, t.ct - 50));
        }
        const int hpBefore = t.hp;
        t.hp = std::int16_t(std::max(0, t.hp - hit.damage));
        if (t.side == kMonsters && t.rank == 3) { // the world boss: who hurt it, and how much (for the spoils)
            m_wb.hp = t.hp;
            if (a.side == kHeroes)
                if (const Player* hero = FindPlayer(a.id)) {
                    auto& d = m_wb.dealt[hero->heroId];
                    d.first = hero->name;
                    d.second += hpBefore - t.hp;
                }
        }
        if (!opportunity) a.facing = std::uint8_t(FacingToward(t.i - a.i, t.j - a.j));
        b.busy = kAttackSeconds;
        ++m_swings;
        if (hit.flags & kHitMiss) ++m_misses;
        if (hit.flags & kHitCrit) ++m_crits;
        if (opportunity) ++m_opportunity;
        SendBattle(b, wire::Hit(b.id, {a.side, a.id}, {t.side, t.id}, hit.damage, t.hp, hit.flags, a.facing, hit.natural, hit.total));
        if (a.side == kMonsters && MonsterKindOf(a.kind) == MonsterKind::Mummy && hit.damage > 0 && a.hp < a.maxHp) { // its touch drains life
            const int drained = std::min<int>(std::max(1, hit.damage * 2 / 5), a.maxHp - a.hp);
            a.hp = std::int16_t(a.hp + drained);
            SendBattle(b, wire::Heal(b.id, {a.side, a.id}, drained, a.hp, a.potions));
        }
        SyncWorld(b, a);
        if (t.hp > 0) return;
        t.alive = false;
        if (t.side == kMonsters) { // gone from the world too
            std::erase_if(m_groups[std::size_t(b.group)].members, [&](const Monster& m) { return m.id == t.id; });
        } else if (Player* p = FindPlayer(t.id)) { // a hero falls: some experience is lost (never a level)
            const int lost = DeathXpLoss(p->progress);
            if (lost > 0) {
                p->progress.xp -= std::uint32_t(lost);
                Tell(*p, std::format("You fell, and lost {} experience.", lost));
                SendProgress(*p, 0, 0);
                SaveProgress(*p);
            }
            ++m_heroDeaths;
        }
    }

    void UseSkill(Battle& b, int self, int slot, int target) {
        BattleUnit& me = b.units[std::size_t(self)];
        const SkillDef& s = ClassSkill(CharacterClass(me.kind), slot);
        const UnitKey key{me.side, me.id};
        b.acted = true;
        me.cool[std::size_t(slot)] = s.cooldown;
        ++m_skills;
        SendBattle(b, wire::Skill(b.id, key, slot));
        const std::vector<int> others = rules::SkillAlsoHits(b.units, self, target, s);
        switch (s.effect) {
            case SkillEffect::Heal: {
                BattleUnit& t = b.units[std::size_t(target)];
                const int heal = std::min<int>(std::max(1, int(std::lround(float(t.maxHp) * s.power))), t.maxHp - t.hp);
                t.hp = std::int16_t(t.hp + heal);
                b.busy = kPotionSeconds;
                SendBattle(b, wire::Heal(b.id, {t.side, t.id}, heal, t.hp, t.potions));
                break;
            }
            case SkillEffect::Dash: b.moved = false, b.busy = 0.5f; break;
            case SkillEffect::Around:
                for (int k : others) Strike(b, self, k, false, &s);
                break;
            case SkillEffect::Splash: {
                const UnitKey main{b.units[std::size_t(target)].side, b.units[std::size_t(target)].id};
                std::vector<UnitKey> rest;
                for (int k : others) rest.push_back({b.units[std::size_t(k)].side, b.units[std::size_t(k)].id});
                Strike(b, self, target, false, &s);
                SkillDef weaker = s;
                weaker.power = s.power * s.splash;
                for (UnitKey k : rest) // (by key: a felled unit stays in the list, but check it's still standing)
                    if (const int u = rules::Find(b.units, k.side, k.id); u >= 0 && b.units[std::size_t(u)].alive) Strike(b, self, u, false, &weaker);
                (void)main;
                break;
            }
            default: Strike(b, self, target, false, &s); break;
        }
        b.busy = std::max(b.busy, kAttackSeconds + 0.3f);
        SendTurn(b); // (what's left this turn, and the ability resting)
    }

    void DoAttack(Battle& b, int self, int target) {
        b.acted = true;
        Strike(b, self, target, false);
    }

    void FinishTurn(Battle& b, int facing = kAutoFacing) {
        const int self = rules::Find(b.units, b.turn.side, b.turn.id);
        if (self >= 0) {
            BattleUnit& u = b.units[std::size_t(self)];
            u.facing = std::uint8_t(facing >= 0 && facing < 4 ? facing : rules::FaceNearestEnemy(b.units, self));
            b.script.clear();
            rules::EndTurn(u, b.moved, b.acted);
            SendBattle(b, wire::Face(b.id, b.turn, u.facing));
            SyncWorld(b, u);
        }
        b.hasTurn = false;
        b.busy = std::max(b.busy, 0.25f);
    }

    // A player's choice on their turn. Anything that isn't allowed right now is simply ignored.
    void HandleAct(Player& p, BattleAction action, int i, int j, UnitKey target) {
        Battle* b = BattleOf(p);
        if (!b || !b->hasTurn || !(b->turn == UnitKey{kHeroes, p.id}) || b->busy > 0.0f || !b->script.empty()) return;
        const int self = rules::Find(b->units, kHeroes, p.id);
        if (self < 0 || !b->units[std::size_t(self)].alive) return;
        BattleUnit& me = b->units[std::size_t(self)];
        switch (action) {
            case BattleAction::Move: {
                if (b->moved || !b->field.IsFloor(i, j)) return;
                const int tile = BattleField::Index(i, j);
                if (rules::Reachable(b->field, b->units, self).steps[std::size_t(tile)] <= 0) return;
                DoMove(*b, self, tile);
                break;
            }
            case BattleAction::Attack: {
                const int t = rules::Find(b->units, target.side, target.id);
                if (b->acted || t < 0 || !rules::CanAttack(b->field, me, me.i, me.j, b->units[std::size_t(t)])) return;
                DoAttack(*b, self, t);
                break;
            }
            case BattleAction::Potion: {
                if (b->acted || me.potions == 0 || me.hp >= me.maxHp) return;
                const int heal = std::min<int>(kPotionHeal, me.maxHp - me.hp);
                me.hp = std::int16_t(me.hp + heal);
                --me.potions;
                b->acted = true;
                b->busy = kPotionSeconds;
                SendBattle(*b, wire::Heal(b->id, b->turn, heal, me.hp, me.potions));
                break;
            }
            case BattleAction::Skill: { // a class ability (i: which)
                const int t = target.id ? rules::Find(b->units, target.side, target.id) : self;
                if (b->acted || i < 0 || i >= kSkillSlots || !SkillUnlocked(me, i) || me.cool[std::size_t(i)] ||
                    !rules::SkillValid(b->field, b->units, self, i, t))
                    return;
                UseSkill(*b, self, i, t);
                break;
            }
            case BattleAction::EndTurn: FinishTurn(*b, i); break; // i: the way to face
            case BattleAction::Escape: { // over the rim of the field and away (the enemy in front gets a swing first)
                if (!rules::IsRim(b->field, me.i, me.j)) return;
                const UnitKey key{me.side, me.id};
                for (const rules::Provoke& pv : rules::PathProvokes(b->field, b->units, self, {-1}))
                    b->script.push_back({Battle::Step::Swing, key, {}, {b->units[std::size_t(pv.unit)].side, b->units[std::size_t(pv.unit)].id}});
                b->script.push_back({Battle::Step::Flee, key, {}, {}});
                RunStep(*b);
                break;
            }
            default: break;
        }
    }

    void Escape(Player& p, Battle& battle) {
        Battle* b = &battle;
        const int self = rules::Find(b->units, kHeroes, p.id);
        if (self < 0) return;
        const BattleUnit& me = b->units[std::size_t(self)];
        const glm::vec2 tile = b->field.TileCentre(me.i, me.j);
        const glm::vec2 out = glm::length(tile - b->centre) > 0.01f ? glm::normalize(tile - b->centre) : glm::vec2(1.0f, 0.0f);
        CarryHealth(p, *b);
        SendProgress(p, 0, 0);
        SaveProgress(p);
        std::erase(b->players, p.id);
        std::erase_if(b->units, [&](const BattleUnit& u) { return u.side == kHeroes && u.id == p.id; });
        b->hasTurn = false;
        b->busy = 0.4f;
        p.battle = 0;
        p.state.locked = false;
        p.state.pos = ZoneOf(b->realm).Resolve(b->centre + out * (kBubbleRadius + 1.5f), kPlayerRadius);
        p.queue.clear();
        p.safe = kSafeSeconds + 4.0f;
        Writer w(Msg::BattleLeft);
        w.U16(b->id);
        w.U16(p.id);
        Broadcast(w);
        SendBattle(*b, wire::State(b->id, b->units));
        Log(std::format("Battle #{}: {} escaped ({} players inside)", b->id, p.name, b->players.size()));
    }

    void EndBattle(Battle& b, BattleResult result) {
        Group& g = m_groups[std::size_t(b.group)];
        g.battle = 0;
        if (g.world) // the giant keeps its wounds
            for (const BattleUnit& u : b.units)
                if (u.side == kMonsters && u.rank == 3) m_wb.hp = std::max(0, int(u.hp));
        for (std::uint16_t id : b.players) // what health and potions they have left, they keep
            if (Player* p = FindPlayer(id)) {
                CarryHealth(*p, b);
                if (result == BattleResult::Lost) p->hp = std::max(1, MaxHp(*p) / 4); // carried back to the inn, in a bad way
            }
        if (result == BattleResult::Won) {
            g.alive = false;
            g.respawn = g.boss ? kBossRespawnSeconds : !IsSurface(g.realm) ? kCryptRespawnSeconds : kRespawnSeconds;
            if (g.world) WorldBossFelled();
            ++m_battlesWon;
            // Experience for every skeleton felled, shared by the heroes who stayed (standing or not).
            int total = 0;
            for (const BattleUnit& u : b.units)
                if (u.side == kMonsters) total += MonsterXp(MonsterKind(u.kind), u.level) * RankXp(u.rank);
            const int share = b.players.empty() ? 0 : std::max(1, total / int(b.players.size()));
            // Loot: each skeleton may drop gold (shared out evenly) and an item (to one hero, at random).
            int gold = 0;
            std::map<std::uint16_t, std::vector<std::uint8_t>> items; // who found what
            std::map<std::uint16_t, std::array<std::uint8_t, std::size_t(Mat::Count)>> mats;
            const auto someone = [&] { return b.players[std::size_t(m_lootRng.Int(int(b.players.size())))]; };
            const bool night = Night() && IsSurface(b.realm); // (more gold, and better finds, at night)
            for (const BattleUnit& u : b.units) {
                if (u.side != kMonsters) continue;
                ++m_felled;
                const bool elite = u.rank != 0;
                if (elite || m_lootRng.Float() < kGoldDropChance * (night ? 1.3f : 1.0f)) {
                    gold += int(std::lround(float(6 + m_lootRng.Int(9)) * (1.0f + 0.4f * float(u.level - 1)) * (u.rank == 2 ? 6.0f : elite ? 3.0f : 1.0f) * (night ? 1.5f : 1.0f)));
                    ++m_goldDrops;
                }
                if (b.players.empty()) continue;
                // materials for the smith: bones from any skeleton, an Ember Core from a champion
                if (elite || m_lootRng.Float() < kBoneDropChance) mats[someone()][std::size_t(Mat::Bone)] += std::uint8_t(elite ? 3 : 1);
                if (u.rank == 2 || (elite && m_lootRng.Float() < kEliteEmberChance)) mats[someone()][std::size_t(Mat::Ember)] += 1, ++m_emberDrops;
                const float roll = m_lootRng.Float() * (night ? 0.67f : 1.0f);
                const bool uncommon = roll < (elite ? kEliteUncommonChance : kUncommonDropChance), common = !uncommon && roll < kUncommonDropChance + kCommonDropChance;
                if (!uncommon && !common) continue;
                (uncommon ? m_uncommonDrops : m_commonDrops)++;
                std::vector<std::uint8_t> pool;
                for (int id = 1; id <= ItemCount(); ++id)
                    if (Item(std::uint8_t(id))->rarity == (uncommon ? Rarity::Uncommon : Rarity::Common) && (m_home == Realm::Sunscar || !DesertItem(std::uint8_t(id))))
                        pool.push_back(std::uint8_t(id));
                items[someone()].push_back(pool[std::size_t(m_lootRng.Int(int(pool.size())))]);
            }
            const int goldEach = b.players.empty() ? 0 : (gold + int(b.players.size()) - 1) / int(b.players.size());
            for (std::uint16_t id : b.players)
                if (Player* p = FindPlayer(id)) {
                    int found = goldEach;
                    std::vector<std::uint8_t> kept;
                    for (std::uint8_t item : items[id]) {
                        if (int(p->gear.bag.size()) < kBagMax) p->gear.bag.push_back(item), kept.push_back(item);
                        else found += Item(item)->value; // a full bag: it is sold on the spot
                    }
                    p->gear.gold += std::uint32_t(found);
                    const auto& got = mats[id];
                    for (std::size_t m = 0; m < got.size(); ++m) p->gear.mats[m] = std::uint16_t(std::min(999, p->gear.mats[m] + got[m]));
                    SendInventory(*p, found, kept, got.data());
                    int gained = share;
                    for (std::uint16_t other : b.players) // fought beside their party: a bonus
                        if (const Player* o = FindPlayer(other); o && o != p && SameParty(*o, *p)) {
                            gained = share * (100 + kPartyBonusPercent) / 100;
                            break;
                        }
                    const int levels = GainXp(p->progress, gained);
                    if (levels) p->hp = MaxHp(*p); // a new level: back to full health
                    SendProgress(*p, gained, levels);
                    SaveProgress(*p);
                    { // quests: skeletons felled here (and the boss)
                        int felled = 0;
                        for (const BattleUnit& u : b.units) felled += u.side == kMonsters ? 1 : 0;
                        const Region where = IsSurface(g.realm) ? ZoneOf(g.realm).RegionAt(g.home) : Region::Depths;
                        AdvanceQuests(*p, QuestKind::Slay, std::uint8_t(where), felled, g.realm);
                        if (g.boss) AdvanceQuests(*p, QuestKind::Boss, 0, 1, g.realm);
                    }
                    if (g.boss) { // the way to the hoard is open
                        p->chestKey = true;
                        SendRealm(*p);
                        Tell(*p, g.realm == Realm::Rootdeep ? "The Hollow Witch falls! Her hoard lies beyond - and a crystal to carry you home."
                                 : g.realm == Realm::Tomb   ? "The Sun King falls! His hoard lies beyond - and a crystal to carry you home."
                                                            : "The Bone King falls! His hoard lies beyond - and a crystal to carry you home.");
                    }
                    if (levels) {
                        Broadcast(Info(*p)); // everyone sees the new level
                        ServerChat(std::format("{} reached level {}!", p->name, p->progress.level));
                    }
                }
        } else { // the skeletons keep the field and wander home
            g.target = g.home;
            if (!g.members.empty()) g.centre = g.members.front().pos;
            if (result == BattleResult::Lost) ++m_battlesLost;
        }
        for (std::uint16_t id : b.players)
            if (Player* p = FindPlayer(id)) {
                p->battle = 0;
                p->state.locked = false;
                p->safe = kSafeSeconds + (result == BattleResult::Lost ? 6.0f : 3.0f); // the ending plays on their screens
                if (result != BattleResult::Won) SendProgress(*p, 0, 0), SaveProgress(*p);
            }
        Writer w(Msg::BattleEnd);
        w.U16(b.id);
        w.U8(std::uint8_t(result));
        Broadcast(w);
        if (result == BattleResult::Lost) // knocked out: wake up at the inn's door (carried up from the crypt, if need be)
            for (std::uint16_t id : b.players)
                if (Player* p = FindPlayer(id)) {
                    const float a = float(p->id % 8) * 0.785f;
                    MoveTo(*p, m_home, m_zone.InnDoor() + glm::vec2(std::sin(a), std::cos(a)) * 1.2f);
                }
        Log(std::format("Battle #{} {} after {} turns", b.id,
                        result == BattleResult::Won ? "won" : result == BattleResult::Lost ? "lost" : "abandoned", b.turns));
    }

    void UpdateBattles() {
        // Walking into a bubble joins that battle, immediately.
        for (auto& [peer, p] : m_players) {
            if (!p->joined || p->battle) continue;
            p->fullNotice = std::max(0.0f, p->fullNotice - kTickDt);
            for (Battle& b : m_battles) {
                if (b.realm != p->realm || glm::distance(p->state.pos, b.centre) >= kBubbleRadius) continue;
                if (CanEngage(*p) && int(b.players.size()) < b.cap) AddToBattle(b, *p, true);
                if (p->battle) break;
                // Can't join (the battle is full, or they've only just left one): the bubble keeps them out.
                if (int(b.players.size()) >= b.cap && p->fullNotice <= 0.0f) {
                    Tell(*p, std::format("That battle is full ({} heroes).", b.cap));
                    p->fullNotice = 8.0f;
                }
                p->state.pos = OutsideBubbles(p->state.pos, kPlayerRadius, p->realm);
            }
        }
        for (std::size_t n = 0; n < m_battles.size();) {
            Battle& b = m_battles[n];
            const auto finish = [&](BattleResult result) {
                EndBattle(b, result);
                m_battles.erase(m_battles.begin() + std::ptrdiff_t(n));
            };
            if (b.players.empty()) {
                finish(BattleResult::Abandoned);
                continue;
            }
            ++n;
            const bool heroTurn = b.hasTurn && b.turn.side == kHeroes;
            if (heroTurn) b.turnLeft -= kTickDt;
            if ((b.busy -= kTickDt) > 0.0f) continue; // the last action is still playing
            if (!b.script.empty()) { // the rest of a walk, or a blow it provoked
                RunStep(b);
                continue;
            }
            int heroes = 0, monsters = 0;
            for (const BattleUnit& u : b.units)
                if (u.alive) (u.side == kHeroes ? heroes : monsters)++;
            if (monsters == 0 || heroes == 0) {
                --n;
                finish(monsters == 0 ? BattleResult::Won : BattleResult::Lost);
                continue;
            }
            if (!b.hasTurn) { // who's next?
                const int k = rules::NextUnit(b.units);
                if (k < 0) continue;
                b.turn = {b.units[std::size_t(k)].side, b.units[std::size_t(k)].id};
                b.units[std::size_t(k)].reaction = true; // its opportunity attack is back
                b.hasTurn = true;
                b.moved = b.acted = false;
                b.turnLeft = kTurnSeconds;
                ++b.turns;
                SendTurn(b);
                if (b.turn.side == kMonsters) b.busy = 0.6f; // a skeleton "thinks"
                continue;
            }
            const int self = rules::Find(b.units, b.turn.side, b.turn.id);
            if (self < 0 || !b.units[std::size_t(self)].alive) {
                b.hasTurn = false;
                continue;
            }
            if (heroTurn) {
                if (b.turnLeft <= 0.0f) FinishTurn(b); // (otherwise the player ends it, choosing a facing)
                continue;
            }
            // A skeleton's turn: walk, then strike.
            if (!b.moved) {
                const rules::Plan plan = rules::Choose(b.field, b.units, self, true, true);
                b.moved = true;
                if (plan.moveTile >= 0) {
                    DoMove(b, self, plan.moveTile);
                    continue;
                }
            }
            if (!b.acted) {
                const rules::Plan plan = rules::Choose(b.field, b.units, self, false, true);
                b.acted = true;
                if (plan.target >= 0) {
                    DoAttack(b, self, plan.target);
                    continue;
                }
            }
            FinishTurn(b);
        }
    }

    // ======================================================================================
    void Tick() {
        ++m_tick;
        if ((m_partyClock += kTickDt) >= 1.0f) { // where everyone in a party is, and how they're doing
            m_partyClock = 0.0f;
            for (const auto& [id, party] : m_parties) SendParty(party);
        }
        for (auto& [peer, p] : m_players) p->inviteLeft = std::max(0.0f, p->inviteLeft - kTickDt);
        for (auto& [peer, p] : m_players) {
            if (!p->joined) continue;
            p->safe = std::max(0.0f, p->safe - kTickDt);
            // One input per tick, two when a backlog built up (network hiccup), so everyone catches up.
            const int steps = p->queue.size() > 2 ? 2 : 1; // keeps each player at most ~2 inputs (66 ms) behind
            for (int i = 0; i < steps; ++i) {
                if (p->queue.empty()) {
                    p->state.speed = 0.0f;
                    break;
                }
                const MoveInput in = p->queue.front();
                p->queue.pop_front();
                StepMove(p->state, in, ZoneOf(p->realm)); // a locked player (in a battle) stays put
                p->ackSeq = in.seq;
            }
        }
        UpdateGroups();
        UpdateWorldBoss();
        UpdateBattles();
        UpdateNodes();
        if (m_tick % kSnapshotEvery == 0) SendSnapshots();
    }

    void SendSnapshots() {
        // Interest management: each client gets only the players and monsters within kInterestRadius of it.
        std::vector<const Player*> joined;
        for (auto& [peer, p] : m_players)
            if (p->joined) joined.push_back(p.get());
        std::vector<const Player*> nearby;
        std::vector<const Monster*> monsters;
        for (const Player* me : joined) {
            Writer w(Msg::Snapshot);
            w.U32(m_tick);
            w.U32(me->ackSeq);
            w.F32(me->state.pos.x);
            w.F32(me->state.pos.y);
            w.U16(me->battle);
            nearby.clear();
            for (const Player* o : joined)
                if (o != me && o->realm == me->realm && glm::distance(o->state.pos, me->state.pos) < kInterestRadius) nearby.push_back(o);
            if (nearby.size() > std::size_t(kSnapshotPlayers)) { // a crowd: the nearest (and your party: see PartyMates)
                const auto score = [me, this](const Player* o) {
                    return glm::distance(o->state.pos, me->state.pos) - (SameParty(*me, *o) ? 1000.0f : 0.0f);
                };
                std::nth_element(nearby.begin(), nearby.begin() + kSnapshotPlayers, nearby.end(),
                                 [&](const Player* a, const Player* b) { return score(a) < score(b); });
                nearby.resize(std::size_t(kSnapshotPlayers));
            }
            w.U16(std::uint16_t(nearby.size()));
            for (const Player* o : nearby) {
                w.U16(o->id);
                w.Pos(o->state.pos.x);
                w.Pos(o->state.pos.y);
                w.U8(PackYaw(o->state.yaw));
                w.U8(PackSpeed(o->state.speed));
            }
            monsters.clear();
            for (const Group& g : m_groups)
                if (g.alive && g.realm == me->realm && glm::distance(g.centre, me->state.pos) < kInterestRadius + 4.0f)
                    for (const Monster& m : g.members) monsters.push_back(&m);
            w.U16(std::uint16_t(monsters.size()));
            for (const Monster* m : monsters) {
                w.U16(m->id);
                w.U8(std::uint8_t(std::uint8_t(m->kind) | (m->elite || m->giant ? kEliteBit : 0) | (m->boss || m->giant ? kBossBit : 0)));
                w.Pos(m->pos.x);
                w.Pos(m->pos.y);
                w.U8(PackYaw(m->yaw));
                w.U8(PackSpeed(m->speed));
            }
            Send(me->peer, w, false);
        }
    }

    ENetHost* m_host = nullptr;
    int m_max;
    Zone m_zone;
    Zone m_under{1337, Realm::Crypt}; // the dungeon below this zone (set with the zone: Below)
    const Zone& ZoneOf(Realm r) const { return IsSurface(r) ? m_zone : m_under; }
    std::map<ENetPeer*, std::unique_ptr<Player>> m_players;
    std::vector<Group> m_groups;
    std::vector<Battle> m_battles;
    std::uint16_t m_nextMonsterId = 1, m_nextBattleId = 1;
    struct WorldBossState {
        int group = -1;          // its group (in m_groups)
        int phase = 0;           // 0 quiet, 1 coming (warned), 2 up
        float timer = 1e9f;      // seconds: to the next warning, to rising, to leaving
        int hp = 0, maxHp = 0;   // its health, kept from fight to fight
        glm::vec2 site{0.0f};    // where it rises
        std::map<std::int64_t, std::pair<std::string, int>> dealt; // hero id -> (name, harm done)
        float broadcast = 0.0f;  // seconds to the next update to the zone
    } m_wb;
    double m_bossHours = 0.0;
    int m_battlesStarted = 0, m_battlesWon = 0, m_battlesLost = 0;
    Store m_store{kDatabase};
    Realm m_home = Realm::Valley;       // this server's zone
    std::array<Link, std::size_t(Realm::Count)> m_links{}; // where each other zone's server is
    secure::KeyPair m_key;
    std::vector<std::uint8_t> m_stock; // on the shop's shelves (ShopStock)
    std::uint32_t m_restock = 0;
    int m_bought = 0, m_questsDone = 0, m_skills = 0;
    bool m_wasNight = false;
    std::int64_t m_ticksRun = 0;
    double m_backupHours = 0.0;
    int m_backupKeep = 14;
    Clock::time_point m_lastBackup = Clock::now();
    std::map<std::uint16_t, Party> m_parties;
    std::uint16_t m_nextParty = 0;
    float m_partyClock = 0.0f;
    struct Strikes {
        int count = 0;
        double since = 0.0;
    };
    std::map<std::string, Strikes> m_strikes; // wrong passwords, by account (lower case)
    static double Seconds() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }
    Rng m_lootRng{0xB00B1E5u};
    int m_felled = 0, m_goldDrops = 0, m_commonDrops = 0, m_uncommonDrops = 0, m_emberDrops = 0, m_gathered = 0, m_crafted = 0, m_chests = 0;
    long m_swings = 0, m_misses = 0, m_crits = 0, m_opportunity = 0, m_heroDeaths = 0;
    std::vector<float> m_nodeTimer; // per resource node: seconds until it grows back (0 = there)
    std::uint32_t m_tick = 0;
    std::uint64_t m_bytesOut = 0, m_bytesIn = 0;
    double m_tickSeconds = 0;
    int m_ticksSinceStats = 0;
};

} // namespace

int main(int argc, char** argv) {
    // realms_server.cfg (or --config <file>) first, then the command line on top
    std::string configPath = "realms_server.cfg";
    for (int i = 1; i + 1 < argc; ++i)
        if (std::strcmp(argv[i], "--config") == 0) configPath = argv[i + 1];
    Config config;
    config.Load(configPath);
    for (int i = 1; i + 1 < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--config") { ++i; continue; }
        if (a.rfind("--", 0) == 0 && config.Set(a.substr(2) == "max" ? "max" : a.substr(2) == "backup" ? "backup_hours" : a.substr(2), argv[i + 1])) ++i;
    }
    if (config.backupHours < 0) config.backupHours = config.zone == Realm::Valley ? 6.0 : 0.0;
    if (!config.port) config.port = ZonePort(config.zone);
    if (config.legacyPort) { // link = host:port (one other zone): the port is that zone's
        int neighbours = 0;
        Realm only = Realm::Valley;
        for (int z = 0; z < int(Realm::Count); ++z)
            if (Neighbours(config.zone, Realm(z))) ++neighbours, only = Realm(z);
        if (neighbours == 1 && !config.links[std::size_t(only)].port) config.links[std::size_t(only)].port = config.legacyPort;
    }

    if (enet_initialize() != 0) {
        std::fprintf(stderr, "Could not start networking\n");
        return 1;
    }
    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);
    std::thread(ConsoleLines).detach(); // (type "help" in the server window)
    try {
        Server server(config.port, config.maxPlayers, config.zone, config.links, config.backupHours, config.backupKeep);
        server.SetBossHours(config.bossHours);
        server.Run(config.stats);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Server error: %s\n", e.what());
        enet_deinitialize();
        return 1;
    }
    enet_deinitialize();
    std::fflush(stdout);
    std::_Exit(0); // (the console thread may still be waiting on a line)
}
