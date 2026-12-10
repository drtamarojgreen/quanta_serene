#ifndef ACTIVITY_H
#define ACTIVITY_H

#include <string>
#include <vector>

#include "Database.h"
#include "TimeUtil.h"

// The record of what staff and administrators do in the terminal application and on the
// conflict panel, including what they only look at. The terminal's accounts can add to it
// but not change it, and only administrators can read it.

struct Activity {
    Instant at = 0;
    std::string account, application, action, detail;
    int entryId = 0;
};

/// `application` is terminal or web. The database fills in the time, and for the terminal
/// the account that is signed in; `account` is for people who signed in on the web.
void logActivity(Database db, const std::string& application, const std::string& action, int entryId = 0, const std::string& detail = "",
                 const std::string& account = "");

/// Newest first. `who` limits it to one account, `entryId` to one appointment.
std::vector<Activity> readActivity(Database& db, int days, const std::string& who = "", int entryId = 0, int limit = 5000);

#endif
