#ifndef APPOINTMENTBOOK_H
#define APPOINTMENTBOOK_H

#include "StaffSchedule.h"

// What staff do with appointments beyond answering requests: booking, recurring
// appointments, completion and follow-ups. Like StaffSchedule, not part of the
// web server.

/// How often something repeats: every `count` days, weeks or months. Months keep the
/// weekday: the third Monday, or the last one if a month has no fifth.
struct Frequency {
    int count = 1;
    char unit = 'w';  ///< d, w or m
    std::string code() const { return std::to_string(count) + unit; }
    std::string label() const;
};
/// Reads daily, weekly, biweekly, monthly, or a number with d, w or m, such as 3w.
std::optional<Frequency> parseFrequency(const std::string& text);
Date step(const Date& from, const Frequency& f, int times);

/// Where a list of repeating appointments ends: after a number of them, or on a date.
struct Limit {
    int count = 0;
    std::optional<Date> until;
};

/// All appointments of a client, latest first.
std::vector<Entry> appointmentsOf(Database& db, int clientId);
/// Clients are recognised by name and contact details, which can go wrong. These put it right:
/// two clients turn out to be one, which keeps the first number, or one appointment is
/// somebody else's, who gets a new number.
int joinClients(Database& db, int keep, int other, const std::string& actor);
int separateClient(Database& db, int entryId, const std::string& actor);

struct NewAppointment {
    Instant start = 0;
    std::string name, phone, email, title;
};
struct Booked { int id = 0; bool emailed = false; };

/// Books a confirmed appointment. Throws TimeTaken if the time is not free.
Booked bookAppointment(Database& db, const NewAppointment& a, const std::string& actor);

struct Occurrence {
    int id = 0;
    Instant start = 0;
    int blocker = 0;  ///< what is in the way, if it could not be confirmed or moved
};
struct SeriesChange {
    std::vector<Occurrence> done, blocked;
    bool emailed = false;  ///< one email for each appointment in `done`
};

/// Makes a confirmed or completed appointment the first of a series. Occurrences whose
/// time is taken are added as pending, so that they show up as conflicts to resolve.
SeriesChange repeatAppointment(Database& db, int id, const Frequency& f, const Limit& limit, const std::string& actor);
/// Adds occurrences to the end of the series that `id` is part of.
SeriesChange extendSeries(Database& db, int id, const Limit& limit, const std::string& actor);
/// Moves an occurrence and all later ones, keeping the rhythm. Later ones whose new time
/// is taken stay where they are. Throws TimeTaken if the first one cannot be moved.
SeriesChange moveSeries(Database& db, int id, Instant start, const std::string& actor);
/// Cancels an occurrence and all later ones. Returns how many.
int cancelSeries(Database& db, int id, const std::string& actor);

struct SeriesSummary { Entry next; int remaining; Instant last; };
std::vector<SeriesSummary> listSeries(Database& db);
/// All occurrences of the series that `id` is part of, in order.
std::vector<Entry> seriesOf(Database& db, int id);

/// Confirmed appointments that have ended but are not marked as completed.
std::vector<Entry> appointmentsToComplete(Database& db);
void completeAppointment(Database& db, int id, const std::string& actor);

/// Books an appointment for a client by number, with the contact details given last. It is a
/// follow-up of their last completed one, if there is any.
Booked bookForClient(Database& db, int clientId, Instant start, const std::string& title, const std::string& actor);
/// Books another appointment for the client of a completed one, under the same number.
Booked bookFollowUp(Database& db, int id, Instant start, const std::string& actor);
std::vector<Entry> followUpsOf(Database& db, int id);

#endif
