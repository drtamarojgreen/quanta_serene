#include "Accounts.h"

#include "Crypto.h"

void setAdminPassword(Database& db, const std::string& username, const std::string& password) {
    std::string hash = hashPassword(password);
    Database::Transaction tx(db);
    Result r = tx.query("INSERT INTO web_accounts (username, password_hash, administrator_id) VALUES ($1, $2, $3) ON CONFLICT (username) DO UPDATE "
                        "SET password_hash = excluded.password_hash, administrator_id = excluded.administrator_id RETURNING id", {username, hash, db.administrator});
    tx.query("DELETE FROM web_sessions WHERE account_id = $1", {r.integer(0, "id")});
    tx.commit();
}

std::optional<std::string> signIn(Database& db, const std::string& username, const std::string& password) {
    Result r = db.query("SELECT id, password_hash FROM web_accounts WHERE username = $1", {username});
    // An unknown name costs as much time as a wrong password, so names cannot be probed.
    static const std::string decoy = hashPassword(randomToken());
    bool ok = verifyPassword(password, r.rows() ? r.text(0, "password_hash") : decoy);
    if (!ok || r.rows() == 0) return std::nullopt;
    std::string token = randomToken();
    db.query("DELETE FROM web_sessions WHERE expires_at < now()");
    db.query("INSERT INTO web_sessions VALUES ($1, $2, $3, now() + interval '12 hours')",
             {sha256Hex(token), r.integer(0, "id"), randomToken()});
    return token;
}

std::optional<Session> findSession(Database& db, const std::string& token) {
    if (token.empty()) return std::nullopt;
    Result r = db.query("SELECT username, csrf_token, administrator_id FROM web_sessions s JOIN web_accounts u ON u.id = s.account_id "
                        "WHERE token_hash = $1 AND expires_at > now()", {sha256Hex(token)});
    if (r.rows() == 0) return std::nullopt;
    return Session{r.text(0, "username"), r.text(0, "csrf_token"), static_cast<int>(r.integer(0, "administrator_id"))};
}

void signOut(Database& db, const std::string& token) {
    db.query("DELETE FROM web_sessions WHERE token_hash = $1", {sha256Hex(token)});
}

bool RateLimiter::allow(const std::string& address) {
    std::lock_guard<std::mutex> lock(mutex);
    Instant cutoff = nowInstant() - seconds;
    if (events.size() > 10000) {
        for (auto it = events.begin(); it != events.end();) it = it->second.back() < cutoff ? events.erase(it) : std::next(it);
    }
    auto& times = events[address];
    while (!times.empty() && times.front() < cutoff) times.pop_front();
    if (times.size() >= limit) return false;
    times.push_back(nowInstant());
    return true;
}
