#ifndef SCHEDULE_H
#define SCHEDULE_H

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "Database.h"
#include "TimeUtil.h"

// Scheduling rules shared by the web server and the staff terminal application.
// Nothing here returns client details or the merged schedule: that is in
// StaffSchedule.h, which the web server is not linked with.

/// A problem to show to the person who asked, as opposed to a fault.
struct UserError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/// The chosen time overlaps something confirmed or busy.
struct TimeTaken : UserError {
    Instant start;
    TimeTaken(Instant start, int blocker)
        : UserError(formatDateTime(start) + " is not free (#" + std::to_string(blocker) + ")."), start(start) {}
};

struct Settings {
    std::string name;  ///< of the administrator
    std::string timeZone;
    bool emailEnabled = false;  ///< the server can email confirmations
    int appointmentMinutes = 30, minNoticeMinutes = 120, horizonDays = 60;
    struct Hours { int opens, closes; };
    std::map<int, std::vector<Hours>> hours;     ///< by weekday, 0 = Sunday; absent = closed
    std::map<Date, std::vector<Hours>> special;  ///< for single days, in place of those; empty = closed
    const std::vector<Hours>& on(const Date& day) const;
};

Settings loadSettings(Database& db);
/// Whether [start, end) is within the office hours of one day, without a break.
bool withinHours(const Settings& s, Instant start, Instant end);

/// Serialises every change to the schedule, so that a check for free time and the
/// write that follows it cannot be separated by another request, sync or program.
void lockSchedule(Database::Transaction& tx);
/// The client that an appointment belongs to: one with the same name and the same phone
/// number or email address, or a new one. If neither was given, the name alone decides, but
/// only if a single client has it. Without a name it is always a new client.
int clientFor(Database::Transaction& tx, const std::string& name, const std::string& phone, const std::string& email);

void addHistory(Database::Transaction& tx, int entryId, const std::string& actor, const std::string& message);

/// Open means within opening hours, in the future, and nothing confirmed then.
struct AlternateTime { Instant start; bool open; };
/// The other times clients gave, by entry, in order of preference.
std::map<int, std::vector<AlternateTime>> alternateTimes(Database& db, const std::vector<int>& ids);
void addAlternateTimes(Database::Transaction& tx, int id, const std::vector<Instant>& times);

/// The entry on the same schedule that keeps [start, end) from being free, or 0. Pending requests do not.
int blockedBy(Database::Transaction& tx, Instant start, Instant end, const std::vector<int>& except = {});

/// Queues an email telling the client that this appointment was confirmed or moved.
/// Returns false if email is off or the client gave no address.
bool queueEmail(Database::Transaction& tx, int id, const std::string& kind);

std::string idArray(const std::vector<int>& ids);  ///< for ANY($1::int[])

struct ConflictSide {
    int id = 0;
    bool appointment = false;
    std::string status, origin;
    Instant start = 0, end = 0;
    std::vector<Instant> alternates;  ///< other times the client gave that are still open
};
struct Conflict {
    std::vector<ConflictSide> sides;
    /// Two or more requests for the same time, of which staff confirm one. Otherwise
    /// there are exactly two sides, at least one of them already confirmed or busy.
    bool competingRequests = false;
    Instant start = 0, end = 0;  ///< the overlapping time
    int occurrences = 1;         ///< more than one when a repeating event is involved
};
struct ConflictList {
    std::vector<Conflict> items;
    int total = 0;
};
/// The most pressing unresolved conflicts: those involving appointments first.
ConflictList listConflicts(Database& db, int limit = 200);

/// Who may change what: the web panel can only act on entries that are in conflict.
enum class Scope { AnyEntry, ConflictsOnly };

/// Declines a pending request or cancels a confirmed appointment.
void removeAppointment(Database& db, int id, const std::string& actor, Scope scope);
/// Moves an appointment to a time with nothing confirmed, keeping its length and status.
/// Returns whether the client is being emailed. Throws TimeTaken if it is not free.
bool moveAppointment(Database& db, int id, Instant start, const std::string& actor, Scope scope);
/// Accepts the overlap of two entries (for a repeating event, of its whole series).
void allowOverlap(Database& db, int a, int b, const std::string& actor);

#endif
