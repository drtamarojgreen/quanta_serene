#ifndef AVAILABILITY_H
#define AVAILABILITY_H

#include <string>
#include <vector>

#include "Schedule.h"

struct Interval { Instant start, end; };

/// Start times on `day` that are within office hours, far enough ahead, inside the
/// booking horizon, and clear of every busy interval.
std::vector<Instant> openSlots(const Settings& s, const Date& day, const std::vector<Interval>& busy, Instant now);

/// Slots that follow one another, as one stretch of time each.
std::vector<Interval> openBlocks(const std::vector<Instant>& slots, int minutes);

/// Open slots for `days` days from `first`, in order.
std::vector<std::vector<Instant>> loadAvailability(Database& db, const Settings& s, const Date& first, int days);

struct AppointmentRequest {
    Instant start = 0;
    std::string token;  ///< from newRequestToken(), so that sending a form twice is harmless
    std::vector<Instant> alternates;  ///< other times the client could come
    std::string name, phone, email, callbackTime, notes;
};
/// Records a request for an open slot and returns the secret token with which the client
/// can look up its status. Any number of clients may request a slot until staff confirm
/// one of them. If the slot is no longer open, the first alternate that is takes its
/// place. Throws UserError if none is open.
std::string requestAppointment(Database& db, const Settings& s, const AppointmentRequest& request);

struct RequestStatus { int id, administrator; std::string status; Instant start, end; };
/// On whichever schedule it is.
std::optional<RequestStatus> findRequest(Database& db, const std::string& token);

#endif
