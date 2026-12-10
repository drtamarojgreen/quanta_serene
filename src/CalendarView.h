#ifndef CALENDARVIEW_H
#define CALENDARVIEW_H

#include <string>
#include <vector>

#include "StaffSchedule.h"

// Daily, weekly and monthly calendars drawn as text. Each takes every entry that
// overlaps the period, and draws lines no wider than `width` columns. Times are boxes
// filled with a shade that says what they are, with or without color:
//
//   ░ open   ▒ requested   ▓ confirmed   █ conflict   / busy   = done

struct ViewStyle {
    int width = 80;        ///< filled exactly
    int height = 0;        ///< lines of the window; 0 for no limit. A month always fits, from 15 on
    bool stretch = false;  ///< makes the lines of a day or week higher, to fill the window
    bool color = false;
    int dayStart = 7 * 60, dayEnd = 21 * 60;  ///< minutes that a day or week shows at least, full hours
    Date today;
    Instant now = 0;  ///< times before this are not shown as open
};

/// A piece of a drawn calendar that stands for something: an entry, an open time, or a day.
struct HotSpot {
    int line, column, width;
    int entry = 0;
    Instant open = 0, openEnd = 0;  ///< the end only if it is more than a single line of a day
    std::optional<Date> day;
    bool first = true;  ///< false for the further lines of one box
};
using HotSpots = std::vector<HotSpot>;

// Each also lists its hot spots if asked to.
std::string dayView(const Date& day, const std::vector<Entry>& entries, const Settings& s, const ViewStyle& style, HotSpots* spots = nullptr);
std::string weekView(const Date& anyDay, const std::vector<Entry>& entries, const Settings& s, const ViewStyle& style, HotSpots* spots = nullptr);
std::string monthView(const Date& anyDay, const std::vector<Entry>& entries, const Settings& s, const ViewStyle& style, HotSpots* spots = nullptr);

Date weekStart(const Date& d);        ///< the Sunday on or before
Date monthStart(const Date& d);
Date addMonths(const Date& d, int months);  ///< the first day of that month
Date monthGridEnd(const Date& d);     ///< the day after the last week shown

/// Columns a string takes up on a terminal.
int displayWidth(const std::string& s);
/// Cuts or pads to exactly `width` columns.
std::string fit(const std::string& s, int width);

#endif
