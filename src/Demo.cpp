#include "Demo.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "CalendarView.h"
#include "Platform.h"
#include "Schedule.h"
#include "TerminalScreen.h"
#include "TerminalTheme.h"

extern const char kDemoScreens[];

namespace {

struct Slide { bool administrator; const char *title, *screen, *text; };

const std::vector<Slide> kSlides = {
    {false, "The main menu", "staff-menu",
     "This is what staff see first. Requests, conflicts and finished visits show how much is waiting. "
     "Click a line, press its number, or use the arrow keys and Enter."},
    {false, "Drop-down menus", "staff-appointments",
     "The same is in the menus at the top of every page, and more. Click one, or press F10 or the underlined letter. "
     "Clients is at the end of this one."},
    {false, "The calendar of a day", "staff-day",
     "Every time is shaded: open, requested, confirmed, conflict or busy in another calendar. Click an appointment to open it, "
     "or an open time to book it. The arrow keys turn the pages. It goes from 7 in the morning until 9 in the evening."},
    {false, "The calendar of a week", "staff-week",
     "d, w and m switch between day, week and month, and g goes to any date. \"2 here\" means that two entries share the time: "
     "click it to see both in the day."},
    {false, "The calendar of a month", "staff-month",
     "Each day shows its open times and appointments as boxes, and how many more can be booked. Click an open box for its details, "
     "an appointment to open it, or a number for the day. f, or Full screen at the top right, uses the whole window."},
    {false, "An open time", "staff-open-time",
     "Which appointments fit, the office hours, and what else is on that day. Choose a time to book it."},
    {false, "Requests from clients", "staff-requests",
     "Clients ask for a time on the booking page or on another site. Nothing is reserved until you confirm it. "
     "Here two clients want the same time. C numbers identify clients, # numbers appointments."},
    {false, "Answering a request", "staff-request",
     "Everything about one request, with how to reach the client. Confirm it for the time asked for or for another time they gave, "
     "move it or decline it. If they gave an email address, they are told automatically."},
    {false, "Conflicts", "staff-conflicts",
     "Overlaps between appointments and all merged calendars. Open either side to move it, or to keep both. "
     "For requests at the same time, confirm one, and find another time for the others."},
    {false, "Clients", "staff-clients",
     "Every client has a number, with phone, email, and the last or next visit. Press / to search. "
     "The number ties all their appointments together, also if two clients have the same name."},
    {false, "One client", "staff-client",
     "All appointments of a client. Choose Book a follow-up to make the next one under the same number."},
    {false, "Booking a follow-up", "staff-follow-up",
     "Type a date and time, or how far ahead: 2w is two weeks after the last visit. If the time is taken, you see what is open that day."},
    {false, "Open times", "staff-open-times",
     "Under Calendar. Two weeks of open times at a glance, for when a client is on the phone. Choose one to book it."},
    {false, "Calendars and office hours", "staff-tools",
     "Under Tools, import calendar files, export the schedule, add online calendars that are checked every two hours, "
     "and change office hours and booking rules."},
    {false, "Working for several administrators", "staff-schedules",
     "With more than one administrator, the menu Schedule chooses whose calendar, clients and requests you work on. "
     "The name is at the top right. Everything that you do is recorded."},
    {true, "The main menu of an administrator", "admin-menu",
     "Administrators have everything that staff have, for their own schedule only. On their own machine they also have notes. "
     "While a client is there, This session is at the top."},
    {true, "Office hours", "admin-hours",
     "Under Calendar, or h in any calendar. Click a weekday to change it, with a break if you like: 9-12 1-5. "
     "Below are days that are different, such as holidays."},
    {true, "Earlier notes", "admin-notes",
     "After the passphrase, page through the client's sessions, the most recent first: Right for older, Left for newer. "
     "Notes have two sections: general notes, and interventions, for medication and other treatment."},
    {true, "Going further back", "admin-older-notes",
     "Each session is a page with its date. Notes are stored encrypted on this machine and nowhere else, and staff cannot see them."},
    {true, "Writing during the session", "admin-writing",
     "w writes a note while the earlier ones stay in view; in a wide window they are beside it. Page Down and Page Up turn them, the most recent first. "
     "Ctrl-S saves."},
    {true, "The notes of this session", "admin-session",
     "Saved notes cannot be changed; to correct one, write another. Notes lock after an hour without a key or click, "
     "and then ask for the passphrase again."},
    {true, "More tools", "admin-tools",
     "Administrators also see who used the notes, and what everyone did."},
    {true, "The record of activity", "admin-activity",
     "Who did or looked at what, and when. Staff cannot read or change it. That is the end of the tour: press s or a to see a part again, or q to leave."},
};

std::map<std::string, std::vector<std::string>> screens() {
    std::map<std::string, std::vector<std::string>> out;
    std::istringstream in(kDemoScreens);
    std::string name;
    for (std::string l; std::getline(in, l);) {
        if (l.compare(0, 2, "@@") == 0) name = l.substr(2);
        else if (!name.empty()) out[name].push_back(l);
    }
    return out;
}

/// The calendars are drawn anew, so that they show the current month, and fill the window.
std::vector<std::string> sampleCalendar(const std::string& screen, int width, int height, bool stretch) {
    Settings s;
    for (int d = 1; d <= 5; ++d) s.hours[d] = {{420, 1020}};
    s.hours[4] = {{420, 720}, {780, 1140}};  // Thursdays with a break, and an evening
    ViewStyle style;
    style.width = width;
    style.height = height;
    style.stretch = stretch;
    style.color = true;
    style.now = nowInstant();
    style.today = localDate(style.now);
    Date monday = addDays(style.today, 1);
    while (weekday(monday) != 1) monday = addDays(monday, 1);

    std::vector<Entry> entries;
    auto add = [&](const Date& day, int minute, int length, const std::string& status, const std::string& name, bool conflict = false) {
        Entry e;
        e.id = 12 + static_cast<int>(entries.size());
        e.appointment = status != "busy";
        e.status = e.appointment ? status : "confirmed";
        (e.appointment ? e.name : e.title) = name;
        e.start = localInstant(day, minute);
        e.end = localInstant(day, minute + length);
        (status == "pending" && conflict ? e.contested : e.conflict) = conflict;
        entries.push_back(e);
    };
    const Date firstMonday = addDays(monday, -35);
    for (int w = 0; w < 11; ++w) {
        const Date start = addDays(firstMonday, 7 * w);
        const std::string visited = start < style.today ? "completed" : "confirmed";
        add(start, 600, 30, visited, "Ana Ruiz");
        add(start, 720, 60, "busy", "Team meeting");
        add(addDays(start, 2), 840, 60, addDays(start, 2) < style.today ? "completed" : "confirmed", "Omar Aziz");
        if (w % 2) add(addDays(start, 3), 1020, 60, addDays(start, 3) < style.today ? "completed" : "confirmed", "Grace Kim");
    }
    add(monday, 660, 30, "pending", "Ben Ode", true);
    add(monday, 660, 30, "pending", "Cy Lund", true);
    add(addDays(monday, 1), 780, 60, "confirmed", "Eve Hart", true);
    add(addDays(monday, 1), 810, 60, "busy", "Dentist", true);
    add(addDays(monday, 4), 570, 30, "pending", "Di Moss");
    std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.start < b.start; });

    std::istringstream in(screen == "staff-day" ? dayView(monday, entries, s, style) : screen == "staff-week" ? weekView(monday, entries, s, style)
                                                                                                             : monthView(style.today, entries, s, style));
    std::vector<std::string> out;
    for (std::string l; std::getline(in, l);) out.push_back(l);
    return out;
}

/// One page: what to look at, and the screen that goes below it.
struct DemoPage { std::vector<std::string> head, screen; };
DemoPage pageOf(size_t i, const std::map<std::string, std::vector<std::string>>& all, int width, int height, bool stretch, bool color) {
    const Slide& s = kSlides[i];
    const std::string part = s.administrator ? "FOR ADMINISTRATORS" : "FOR STAFF";
    const std::string count = std::to_string(i + 1) + " of " + std::to_string(kSlides.size()) + " ";
    DemoPage page;
    auto& out = page.head;
    out = {theme::bar(" ✦ " + part + "  ·  " + fit(s.title, std::max(1, width - displayWidth(part) - displayWidth(count) - 8)) + count, width, color, theme::kTopBar)};
    const auto text = wrap(s.text, width);
    for (size_t k = 0; k < std::max<size_t>(3, text.size()); ++k) out.push_back(k < text.size() ? text[k] : "");
    std::string rule = "── sample ";
    while (displayWidth(rule) < width) rule += "─";
    out.push_back(theme::paint(color, theme::kRule, rule));
    // The largest one taken that fits the window.
    auto found = all.find(s.screen);
    int taken = 80;
    const int space = height - static_cast<int>(out.size());
    for (const auto& size : {std::make_pair(120, 30), std::make_pair(160, 42), std::make_pair(200, 52)}) {
        auto larger = all.find(std::string(s.screen) + " " + std::to_string(size.first) + "x" + std::to_string(size.second));
        if (stretch && larger != all.end() && size.first <= width && size.second <= space) {
            found = larger;
            taken = size.first;
        }
    }
    if (found == all.end() || found->second.empty()) return page;
    auto& screen = page.screen;
    const std::string name = s.screen;
    if (name == "staff-day" || name == "staff-week" || name == "staff-month") {
        const int room = height ? std::max(16, height - static_cast<int>(out.size()) - 2) : 0;
        screen.push_back(found->second.front());
        for (const auto& l : sampleCalendar(name, width, room, stretch)) screen.push_back(l);
        while (height && static_cast<int>(screen.size()) < room + 1) screen.push_back("");
        screen.push_back(found->second.back());
    } else {
        screen = found->second;
        if (stretch) while (static_cast<int>(screen.size()) < space) screen.insert(screen.end() - 1, "");
    }
    // Bars go on to the edge of the window.
    for (auto& l : screen) {
        const int missing = width - taken;
        if (missing <= 0 || displayWidth(withoutCodes(l)) != taken || l.size() < 4 || l.compare(l.size() - 4, 4, "\033[0m") != 0) continue;
        const size_t button = std::min(l.rfind("[80"), l.rfind("[Full")), last = l.rfind("\033[7m");
        if (last == std::string::npos) continue;
        l.insert(button != std::string::npos && button > last ? button : l.size() - 4, std::string(missing, ' '));
    }
    if (!color) {  // what is highlighted still is
        for (auto& l : screen) {
            std::string plain;
            for (size_t k = 0; k < l.size(); ++k) {
                if (l[k] != '\033') { plain += l[k]; continue; }
                const size_t end = l.find('m', k);
                const std::string code = l.substr(k, end + 1 - k);
                if (code == "\033[0m" || code == "\033[7m" || code == "\033[4m" || code == "\033[24m") plain += code;
                k = end;
            }
            l = plain;
        }
    }
    return page;
}

}  // namespace

int runDemo() {
    const char* zone = std::getenv("TZ");
    try {
        if (!zone || !*zone) setBusinessTimeZone("America/New_York");
    } catch (const std::exception&) {
        // Without time zones on this machine, the sample is in UTC.
    }
    const auto all = screens();
    const size_t firstForAdministrators = std::find_if(kSlides.begin(), kSlides.end(), [](const Slide& s) { return s.administrator; }) - kSlides.begin();
    if (!platform::canDrawOnScreen()) {
        for (size_t i = 0; i < kSlides.size(); ++i) {
            const DemoPage page = pageOf(i, all, 80, 0, false, false);
            for (const auto* part : {&page.head, &page.screen}) for (const auto& l : *part) std::cout << withoutCodes(l) << "\n";
            std::cout << "\n";
        }
        return 0;
    }
    const bool color = !std::getenv("NO_COLOR");
    TerminalScreen screen;
    size_t at = 0;
    int scroll = 0;
    const std::string next = "→ next", previous = "← back", staff = "s staff", admins = "a administrators", full = "f full screen", leave = "q leave";
    while (true) {
        const DemoPage page = pageOf(at, all, screen.width(), screen.rows() - 1, screen.isFull(), color);
        // The explanation stays; a screen that does not fit can be scrolled.
        const int room = std::max(1, screen.rows() - 1 - static_cast<int>(page.head.size())), length = static_cast<int>(page.screen.size()), hidden = std::max(0, length - room);
        scroll = std::max(0, std::min(scroll, hidden));
        std::vector<std::string> lines = page.head;
        for (int i = 0; i < room; ++i) lines.push_back(scroll + i < length ? page.screen[scroll + i] : "");
        std::string footer;
        std::vector<std::pair<int, int>> buttons;  // the column where each begins, its key
        for (const auto& b : std::vector<std::pair<std::string, int>>{{next, kRight}, {previous, kLeft}, {staff, 's'}, {admins, 'a'}, {full, 'f'}, {leave, 'q'}}) {
            if (!footer.empty()) footer += "  ";
            buttons.push_back({displayWidth(footer), b.second});
            footer += b.first;
        }
        const int footerWidth = displayWidth(footer);
        if (hidden) footer += "  ↑ ↓ more";
        lines.resize(std::max(1, screen.rows() - 1));
        lines.push_back(theme::bar(" " + footer, screen.width(), color, theme::kFooterBar));
        screen.draw(lines);

        const Event e = screen.next();
        int key = 0;
        if (e.kind == Event::Closed) return 0;
        if (e.kind == Event::Refresh) screen.measure();
        else if (e.kind == Event::Key) key = e.key;
        else if (e.kind == Event::WheelDown) key = kDown;
        else if (e.kind == Event::WheelUp) key = kUp;
        else if (e.kind == Event::Click) {
            key = kRight;  // anywhere on the page
            if (e.row == screen.rows() - 1) {
                key = 0;
                if (e.column - 1 < footerWidth) for (const auto& b : buttons) if (e.column - 1 >= b.first) key = b.second;
            }
        }
        const size_t before = at;
        if (key == kRight || key == ' ' || key == kEnter || key == kPageDown || key == 'n') at = std::min(at + 1, kSlides.size() - 1);
        else if (key == kLeft || key == kPageUp || key == 'p' || key == 8 || key == 127) at = at ? at - 1 : 0;
        else if (key == kHome || key == 's') at = 0;
        else if (key == 'a') at = firstForAdministrators;
        else if (key == 'f') screen.setFull(!screen.isFull());
        else if (key == kEnd) at = kSlides.size() - 1;
        else if (key == kDown) ++scroll;
        else if (key == kUp) --scroll;
        else if (key == 'q' || key == kEscape || key == 3 || key == 4) return 0;
        if (at != before) scroll = 0;
    }
}
