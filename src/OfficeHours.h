#ifndef OFFICEHOURS_H
#define OFFICEHOURS_H

#include <string>
#include <vector>

#include "StaffSchedule.h"

// Setting the office hours: for each weekday, and for single days that are different.

/// Reads hours as people write them: "9-5", "9-12 1-5", "09:00-12:00, 13:30-17:00",
/// "8am-12pm", or "closed". Without am or pm, the sense is taken from a working day.
/// Throws UserError if they cannot be understood or overlap.
std::vector<Settings::Hours> parseHours(const std::string& text);
std::string hoursText(const std::vector<Settings::Hours>& hours);   ///< 9:00 AM – 12:00 PM, 1:00 PM – 5:00 PM
std::string shortHours(const std::vector<Settings::Hours>& hours);  ///< 9a-12p, 1p-5p

void setWeekdayHours(Database& db, int weekday, const std::vector<Settings::Hours>& hours);
/// For every day from `first` to `last`. Whatever was set for those days before is replaced.
void setSpecialHours(Database& db, const Date& first, const Date& last, const std::vector<Settings::Hours>& hours);
void removeSpecialHours(Database& db, const Date& first, const Date& last);

/// Confirmed appointments that are still to come and not within the office hours.
std::vector<Entry> appointmentsOutsideHours(Database& db);

#endif
