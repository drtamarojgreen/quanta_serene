#ifndef STAFFSCHEDULE_H
#define STAFFSCHEDULE_H

#include "Schedule.h"

// The composite schedule with client details, for the staff terminal application.
// The Makefile does not link this file into the web server, so the web interface has
// no code that can return it.

struct Entry {
    int id = 0;
    bool appointment = false;
    std::string status, title, name, phone, email, callbackTime, notes, origin, uid;
    Instant start = 0, end = 0;
    std::string frequency;  ///< code of a recurring appointment, e.g. 1w
    int followUpOf = 0;
    int clientId = 0;
    int clientAppointments = 0;  ///< how many the same client has, this one included
    bool missing = false;  ///< no longer listed by the booking site
    Instant siteTime = 0;   ///< a different time the booking site now shows, or 0
    bool conflict = false;  ///< overlaps something confirmed or busy
    bool contested = false; ///< another client requested the same time
};
struct HistoryLine { Instant at; std::string actor, message; };

/// Everything active or completed in [from, to) from all calendars, in order. An event that is in
/// two merged calendars is listed once.
std::vector<Entry> mergedSchedule(Database& db, Instant from, Instant to);
/// Upcoming requests waiting for a call back, oldest request first.
std::vector<Entry> pendingRequests(Database& db);
std::optional<Entry> findEntry(Database& db, int id);
std::map<int, Entry> findEntries(Database& db, const std::vector<int>& ids);
std::vector<HistoryLine> entryHistory(Database& db, int id);
/// Entries in conflict with this one.
std::vector<Entry> overlapping(Database& db, int id);

/// A client, with the contact details given last.
struct Client {
    int id = 0;
    std::string name, phone, email;
    int appointments = 0, latest = 0;  ///< how many, and the ID of the last one
    Instant last = 0, next = 0;        ///< the last visit and the next one, or 0
};
/// Everyone with an appointment, by name. `search` is part of a name, number or address.
std::vector<Client> findClients(Database& db, const std::string& search = "");
std::optional<Client> findClient(Database& db, int clientId);
std::string clientNumber(int clientId);  ///< C7

/// Confirms a pending request, at another time if `start` is given. Refused while it overlaps a busy event or a confirmed
/// appointment, unless staff allowed that overlap. Queues an email to the client if the
/// server can send one and the client gave an address; returns whether it did.
bool confirmAppointment(Database& db, int id, const std::string& actor, std::optional<Instant> start = std::nullopt);
/// Appointments about which the client could not be emailed, until staff say they told the client.
std::vector<Entry> unsentEmails(Database& db);
void markClientTold(Database& db, int id, const std::string& actor);
/// Returns a declined or cancelled appointment to pending, or a completed one to confirmed.
void reopenAppointment(Database& db, int id, const std::string& actor);

/// The merged schedule as one iCalendar file.
std::string exportIcs(const std::vector<Entry>& entries);

#endif
