#pragma once
// Where the server keeps accounts and heroes: realms.db (SQLite), next to RealmsServer.exe.
//
//   accounts: id, name (unique, any case), salt, key (see Crypto.h; empty = not claimed yet), made, last login
//   heroes:   id, account, name (unique, any case), class, look, mask, progress (a line of numbers: see the
//             server's Saved), whether its look still has to come from the player's computer, made, last played
//
// Every change is written straight away (a hero's progress whenever it changes), so a crash or a
// power cut loses nothing but the last moment.

#include "../shared/Crypto.h"
#include "../shared/Shared.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

struct sqlite3;

namespace realms {

struct AccountRow {
    std::int64_t id = 0;
    std::string name;
    crypto::Salt salt{};
    std::optional<crypto::Digest> key; // empty: an account carried over from before accounts, waiting for a password
};

struct HeroRow {
    std::int64_t id = 0, account = 0;
    std::string name;
    CharacterClass cls = CharacterClass::Knight;
    Look look = 0;
    std::array<std::uint8_t, MaskArt::kBytes> mask{};
    std::string progress; // the server's own line of numbers (empty: a new hero)
    bool needsLook = false; // carried over: its look is still on the player's computer
    Realm zone = Realm::Valley; // the zone they were last in (they come back to it)
    std::string quests;         // their quests: "id state count ..." (QuestState)
};

// A hand-over from one zone's server to another's (both share the database): the hero, and when it runs out.
struct Ticket {
    std::int64_t hero = 0, account = 0;
    Realm zone = Realm::Valley; // where it takes them
    Realm from = Realm::Valley; // where they left (they arrive at the gate from it)
};

class Store {
public:
    explicit Store(const std::string& path);
    ~Store();
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    std::optional<AccountRow> FindAccount(std::string_view name);
    // A new account (or claims one carried over): returns its id, 0 if the name is taken.
    std::int64_t SetAccountKey(std::string_view name, const crypto::Salt& salt, const crypto::Digest& key);
    std::int64_t AddUnclaimedAccount(std::string_view name); // (for heroes carried over from the old text file)
    void TouchLogin(std::int64_t account);

    std::vector<HeroRow> Heroes(std::int64_t account);
    std::optional<HeroRow> FindHero(std::string_view name, CharacterClass cls); // (grants, the old file)
    bool HeroNameTaken(std::string_view name);
    std::int64_t AddHero(const HeroRow& hero); // 0 if it couldn't (a taken name)
    void DeleteHero(std::int64_t hero);
    void SetLook(std::int64_t hero, Look look, const std::array<std::uint8_t, MaskArt::kBytes>& mask);
    void SaveProgress(std::int64_t hero, const std::string& progress);
    void TouchPlayed(std::int64_t hero);
    void SetZone(std::int64_t hero, Realm zone);
    void SaveQuests(std::int64_t hero, const std::string& quests);
    // Tickets: made by the zone they leave, taken (once) by the zone they arrive in, within a minute.
    void AddTicket(const crypto::Salt& ticket, const Ticket& t);
    std::optional<Ticket> TakeTicket(const crypto::Salt& ticket);
    std::optional<HeroRow> HeroById(std::int64_t hero);
    std::optional<AccountRow> AccountById(std::int64_t account);
    int CountHeroes();
    int CountAccounts();
    void Backup(const std::string& path); // a consistent copy of the whole database (safe while running)

    void Begin();
    void Commit();

private:
    void Exec(const char* sql);
    sqlite3* m_db = nullptr;
};

} // namespace realms
