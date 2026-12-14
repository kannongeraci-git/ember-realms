#include "Store.h"

#include <sqlite3.h>

#include <chrono>
#include <cstring>
#include <format>
#include <stdexcept>

namespace realms {
namespace {

std::int64_t Now() { return std::int64_t(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count()); }

// A prepared statement that finalises itself.
class Stmt {
public:
    Stmt(sqlite3* db, const char* sql) : m_db(db) {
        if (sqlite3_prepare_v2(db, sql, -1, &m_s, nullptr) != SQLITE_OK) throw std::runtime_error(std::format("database: {} ({})", sqlite3_errmsg(db), sql));
    }
    ~Stmt() { sqlite3_finalize(m_s); }
    Stmt& Int(int i, std::int64_t v) { sqlite3_bind_int64(m_s, i, v); return *this; }
    Stmt& Text(int i, std::string_view v) { sqlite3_bind_text(m_s, i, v.data(), int(v.size()), SQLITE_TRANSIENT); return *this; }
    Stmt& Blob(int i, const void* p, std::size_t n) { sqlite3_bind_blob(m_s, i, p, int(n), SQLITE_TRANSIENT); return *this; }
    Stmt& Null(int i) { sqlite3_bind_null(m_s, i); return *this; }
    bool Row() { // the next row (false at the end)
        const int rc = sqlite3_step(m_s);
        if (rc == SQLITE_ROW) return true;
        if (rc != SQLITE_DONE) m_failed = true;
        return false;
    }
    bool Run() { // a statement with no rows: true if it worked
        const int rc = sqlite3_step(m_s);
        return rc == SQLITE_DONE || rc == SQLITE_ROW;
    }
    std::int64_t ColInt(int c) const { return sqlite3_column_int64(m_s, c); }
    std::string ColText(int c) const {
        const auto* t = sqlite3_column_text(m_s, c);
        return t ? std::string(reinterpret_cast<const char*>(t), std::size_t(sqlite3_column_bytes(m_s, c))) : std::string();
    }
    template <std::size_t N>
    bool ColBlob(int c, std::array<std::uint8_t, N>& out) const {
        if (sqlite3_column_type(m_s, c) != SQLITE_BLOB || sqlite3_column_bytes(m_s, c) != int(N)) return false;
        std::memcpy(out.data(), sqlite3_column_blob(m_s, c), N);
        return true;
    }

private:
    sqlite3* m_db;
    sqlite3_stmt* m_s = nullptr;
    bool m_failed = false;
};

HeroRow ReadHero(const Stmt& s) { // id, account, name, class, look, mask, progress, needs_look, zone
    HeroRow h;
    h.id = s.ColInt(0);
    h.account = s.ColInt(1);
    h.name = s.ColText(2);
    h.cls = CharacterClass(std::clamp<std::int64_t>(s.ColInt(3), 0, std::int64_t(CharacterClass::Count) - 1));
    h.look = Look(s.ColInt(4));
    s.ColBlob(5, h.mask);
    h.progress = s.ColText(6);
    h.needsLook = s.ColInt(7) != 0;
    h.zone = RealmOf(std::uint8_t(s.ColInt(8)));
    if (!IsSurface(h.zone)) h.zone = Realm::Valley;
    h.quests = s.ColText(9);
    return h;
}
constexpr const char* kHeroColumns = "id, account, name, class, look, mask, progress, needs_look, zone, quests";

} // namespace

Store::Store(const std::string& path) {
    if (sqlite3_open(path.c_str(), &m_db) != SQLITE_OK) throw std::runtime_error(std::format("could not open the database {}", path));
    sqlite3_busy_timeout(m_db, 5000); // (two zones' servers share the file: wait a moment for the other's write, even while setting up)
    Exec("PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL; PRAGMA foreign_keys=ON;");
    Exec("CREATE TABLE IF NOT EXISTS accounts ("
         " id INTEGER PRIMARY KEY, name TEXT NOT NULL UNIQUE COLLATE NOCASE, salt BLOB NOT NULL, key BLOB,"
         " made INTEGER NOT NULL, last_login INTEGER)");
    Exec("CREATE TABLE IF NOT EXISTS heroes ("
         " id INTEGER PRIMARY KEY, account INTEGER NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,"
         " name TEXT NOT NULL COLLATE NOCASE, class INTEGER NOT NULL, look INTEGER NOT NULL DEFAULT 0, mask BLOB,"
         " progress TEXT NOT NULL DEFAULT '', needs_look INTEGER NOT NULL DEFAULT 0, made INTEGER NOT NULL, last_played INTEGER,"
         " UNIQUE(name, class))");
    Exec("CREATE INDEX IF NOT EXISTS heroes_by_account ON heroes(account)");
    // (milestone 9) the zone each hero is in, and hand-over tickets between zones' servers
    {
        Stmt has(m_db, "SELECT COUNT(*) FROM pragma_table_info('heroes') WHERE name = 'zone'");
        if (has.Row() && has.ColInt(0) == 0) Exec("ALTER TABLE heroes ADD COLUMN zone INTEGER NOT NULL DEFAULT 0");
    }
    { // (milestone 10) each hero's quests: "id state count" triples
        Stmt has(m_db, "SELECT COUNT(*) FROM pragma_table_info('heroes') WHERE name = 'quests'");
        if (has.Row() && has.ColInt(0) == 0) Exec("ALTER TABLE heroes ADD COLUMN quests TEXT NOT NULL DEFAULT ''");
    }
    Exec("CREATE TABLE IF NOT EXISTS tickets (ticket BLOB PRIMARY KEY, hero INTEGER NOT NULL, account INTEGER NOT NULL, zone INTEGER NOT NULL, expires INTEGER NOT NULL)");
}

Store::~Store() {
    if (m_db) sqlite3_close(m_db);
}

void Store::Exec(const char* sql) {
    char* err = nullptr;
    if (sqlite3_exec(m_db, sql, nullptr, nullptr, &err) != SQLITE_OK) {
        const std::string why = err ? err : "?";
        sqlite3_free(err);
        throw std::runtime_error("database: " + why);
    }
}
void Store::Begin() { Exec("BEGIN"); }
void Store::Backup(const std::string& path) {
    std::string quoted = "'";
    for (char c : path) quoted += c == '\'' ? std::string("''") : std::string(1, c);
    Exec(("VACUUM INTO " + quoted + "'").c_str());
}
void Store::Commit() { Exec("COMMIT"); }

std::optional<AccountRow> Store::FindAccount(std::string_view name) {
    Stmt s(m_db, "SELECT id, name, salt, key FROM accounts WHERE name = ?");
    s.Text(1, name);
    if (!s.Row()) return std::nullopt;
    AccountRow a;
    a.id = s.ColInt(0);
    a.name = s.ColText(1);
    s.ColBlob(2, a.salt);
    crypto::Digest key{};
    if (s.ColBlob(3, key)) a.key = key;
    return a;
}

std::int64_t Store::SetAccountKey(std::string_view name, const crypto::Salt& salt, const crypto::Digest& key) {
    if (auto a = FindAccount(name)) {
        if (a->key) return 0; // (already someone's)
        Stmt s(m_db, "UPDATE accounts SET salt = ?, key = ? WHERE id = ? AND key IS NULL");
        s.Blob(1, salt.data(), salt.size()).Blob(2, key.data(), key.size()).Int(3, a->id);
        return s.Run() && sqlite3_changes(m_db) == 1 ? a->id : 0;
    }
    Stmt s(m_db, "INSERT INTO accounts (name, salt, key, made) VALUES (?, ?, ?, ?)");
    s.Text(1, name).Blob(2, salt.data(), salt.size()).Blob(3, key.data(), key.size()).Int(4, Now());
    return s.Run() ? sqlite3_last_insert_rowid(m_db) : 0;
}

std::int64_t Store::AddUnclaimedAccount(std::string_view name) {
    if (auto a = FindAccount(name)) return a->id;
    crypto::Salt salt{};
    crypto::RandomBytes(salt.data(), salt.size());
    Stmt s(m_db, "INSERT INTO accounts (name, salt, key, made) VALUES (?, ?, NULL, ?)");
    s.Text(1, name).Blob(2, salt.data(), salt.size()).Int(3, Now());
    return s.Run() ? sqlite3_last_insert_rowid(m_db) : 0;
}

void Store::TouchLogin(std::int64_t account) {
    Stmt s(m_db, "UPDATE accounts SET last_login = ? WHERE id = ?");
    s.Int(1, Now()).Int(2, account).Run();
}

std::vector<HeroRow> Store::Heroes(std::int64_t account) {
    Stmt s(m_db, std::format("SELECT {} FROM heroes WHERE account = ? ORDER BY id", kHeroColumns).c_str());
    s.Int(1, account);
    std::vector<HeroRow> out;
    while (s.Row()) out.push_back(ReadHero(s));
    return out;
}

std::optional<HeroRow> Store::FindHero(std::string_view name, CharacterClass cls) {
    Stmt s(m_db, std::format("SELECT {} FROM heroes WHERE name = ? AND class = ?", kHeroColumns).c_str());
    s.Text(1, name).Int(2, int(cls));
    if (!s.Row()) return std::nullopt;
    return ReadHero(s);
}

bool Store::HeroNameTaken(std::string_view name) {
    Stmt s(m_db, "SELECT 1 FROM heroes WHERE name = ? LIMIT 1");
    s.Text(1, name);
    return s.Row();
}

std::int64_t Store::AddHero(const HeroRow& h) {
    Stmt s(m_db, "INSERT INTO heroes (account, name, class, look, mask, progress, needs_look, made) VALUES (?, ?, ?, ?, ?, ?, ?, ?)");
    s.Int(1, h.account).Text(2, h.name).Int(3, int(h.cls)).Int(4, std::int64_t(h.look)).Blob(5, h.mask.data(), h.mask.size());
    s.Text(6, h.progress).Int(7, h.needsLook ? 1 : 0).Int(8, Now());
    return s.Run() ? sqlite3_last_insert_rowid(m_db) : 0;
}

void Store::DeleteHero(std::int64_t hero) {
    Stmt s(m_db, "DELETE FROM heroes WHERE id = ?");
    s.Int(1, hero).Run();
}

void Store::SetLook(std::int64_t hero, Look look, const std::array<std::uint8_t, MaskArt::kBytes>& mask) {
    Stmt s(m_db, "UPDATE heroes SET look = ?, mask = ?, needs_look = 0 WHERE id = ?");
    s.Int(1, std::int64_t(look)).Blob(2, mask.data(), mask.size()).Int(3, hero).Run();
}

void Store::SaveProgress(std::int64_t hero, const std::string& progress) {
    Stmt s(m_db, "UPDATE heroes SET progress = ? WHERE id = ?");
    s.Text(1, progress).Int(2, hero).Run();
}

void Store::TouchPlayed(std::int64_t hero) {
    Stmt s(m_db, "UPDATE heroes SET last_played = ? WHERE id = ?");
    s.Int(1, Now()).Int(2, hero).Run();
}

void Store::SaveQuests(std::int64_t hero, const std::string& quests) {
    Stmt s(m_db, "UPDATE heroes SET quests = ? WHERE id = ?");
    s.Text(1, quests).Int(2, hero).Run();
}

void Store::SetZone(std::int64_t hero, Realm zone) {
    Stmt s(m_db, "UPDATE heroes SET zone = ? WHERE id = ?");
    s.Int(1, int(zone)).Int(2, hero).Run();
}

void Store::AddTicket(const crypto::Salt& ticket, const Ticket& t) {
    { Stmt old(m_db, "DELETE FROM tickets WHERE expires < ?"); old.Int(1, Now()).Run(); }
    Stmt s(m_db, "INSERT INTO tickets (ticket, hero, account, zone, expires) VALUES (?, ?, ?, ?, ?)");
    s.Blob(1, ticket.data(), ticket.size()).Int(2, t.hero).Int(3, t.account).Int(4, int(t.zone) | int(t.from) << 8).Int(5, Now() + 60).Run(); // (zone: where to, and where from << 8)
}

std::optional<Ticket> Store::TakeTicket(const crypto::Salt& ticket) {
    Stmt s(m_db, "SELECT hero, account, zone, expires FROM tickets WHERE ticket = ?");
    s.Blob(1, ticket.data(), ticket.size());
    if (!s.Row()) return std::nullopt;
    Ticket t;
    t.hero = s.ColInt(0), t.account = s.ColInt(1), t.zone = RealmOf(std::uint8_t(s.ColInt(2) & 0xFF)), t.from = RealmOf(std::uint8_t(s.ColInt(2) >> 8 & 0xFF));
    const bool live = s.ColInt(3) >= Now();
    Stmt gone(m_db, "DELETE FROM tickets WHERE ticket = ?"); // (good once)
    gone.Blob(1, ticket.data(), ticket.size()).Run();
    if (!live) return std::nullopt;
    return t;
}

std::optional<HeroRow> Store::HeroById(std::int64_t hero) {
    Stmt s(m_db, std::format("SELECT {} FROM heroes WHERE id = ?", kHeroColumns).c_str());
    s.Int(1, hero);
    if (!s.Row()) return std::nullopt;
    return ReadHero(s);
}

std::optional<AccountRow> Store::AccountById(std::int64_t account) {
    Stmt s(m_db, "SELECT name FROM accounts WHERE id = ?");
    s.Int(1, account);
    if (!s.Row()) return std::nullopt;
    return FindAccount(s.ColText(0));
}

int Store::CountHeroes() {
    Stmt s(m_db, "SELECT COUNT(*) FROM heroes");
    return s.Row() ? int(s.ColInt(0)) : 0;
}
int Store::CountAccounts() {
    Stmt s(m_db, "SELECT COUNT(*) FROM accounts");
    return s.Row() ? int(s.ColInt(0)) : 0;
}

} // namespace realms
