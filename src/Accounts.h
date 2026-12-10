#ifndef ACCOUNTS_H
#define ACCOUNTS_H

#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>

#include "Database.h"
#include "TimeUtil.h"

// Sign-in for the web conflict panel.

struct Session { std::string username, csrfToken; int administrator = 0; };

/// Creates an account for the schedule that `db` is set to, or replaces its password and signs it out everywhere.
void setAdminPassword(Database& db, const std::string& username, const std::string& password);
/// Returns a new session token, or nothing if the name or password is wrong.
std::optional<std::string> signIn(Database& db, const std::string& username, const std::string& password);
std::optional<Session> findSession(Database& db, const std::string& token);
void signOut(Database& db, const std::string& token);

/// Counts events per client address over a sliding period.
class RateLimiter {
public:
    RateLimiter(size_t limit, int seconds) : limit(limit), seconds(seconds) {}
    /// Records an event; false once the address is over the limit.
    bool allow(const std::string& address);

private:
    size_t limit;
    int seconds;
    std::mutex mutex;
    std::map<std::string, std::deque<Instant>> events;
};

#endif
