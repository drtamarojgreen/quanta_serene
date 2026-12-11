// QuantaSereneStaff: the terminal application for staff. It connects directly to
// PostgreSQL, signed in as the staff member's own database account.

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <sstream>

#include "Activity.h"
#include "AppointmentBook.h"
#include "Availability.h"
#include "CalendarParser.h"
#include "CalendarSync.h"
#include "CalendarView.h"
#include "Config.h"
#include "Demo.h"
#include "NotesStore.h"
#include "OfficeHours.h"
#include "Platform.h"
#include "Prompt.h"
#include "ScheduleDatabase.h"
#include "StaffMenu.h"
#include "TerminalTheme.h"
#include "Text.h"

namespace {

using Args = std::vector<std::string>;

const char* kHelp = R"(Menu
  menu                          Open the menu, for mouse and keyboard

Calendar (all calendars merged)
  day, week, month              Open the calendar. Click on anything, or use the keys:
                                  Right / Left   next / previous day, week or month
                                  Down / Up      further: a week, 4 weeks or a year
                                  d w m          switch between day, week and month
                                  t, g           today, go to a date
                                  h              office hours
                                  f              the whole window, or 80 columns
                                  Tab, Enter     choose an entry, open it
                                  q              back
  day DATE, week DATE, month DATE
                                Open it at 2027-03-15, 2027-03, tomorrow, +10d, +6w or +3m
  next [N] / prev [N] / today   Turn the page without the keys
  list [DATE] [DAYS]            The same as a list with ID numbers (default: 7 days)

  schedule [NAME]               Whose schedule to work on, if there are several
  open [DATE] [DAYS]            Times that are open (default: 14 days from today)

Clients
  clients [NAME]                Clients with phone, email, and last and next appointment
  client C7                     One client by number: contact details and all appointments
  show ID                       Everything about one appointment: client, message, history
  sameclient C7 C9              C9 turns out to be C7
  newclient ID                  An appointment is of somebody else with the same name

Requests
  pending                       Requests waiting for an answer, with how to reach the client
  confirm ID                    Confirm a request at the time asked for
  confirm ID N                  ... at the client's alternate time number N
  confirm ID DATE TIME          ... at any other time
  decline ID                    Decline a request

Appointments
  new                           Book an appointment; asks for the details
  new DATE TIME NAME [PHONE] [EMAIL]
  new DATE TIME C7              ... for a client who has a number
  move ID DATE TIME             Move to another time, e.g. move 12 2027-01-31 14:30
  cancel ID                     Cancel a confirmed appointment
  reopen ID                     Undo decline, cancel or complete
  told ID                       You told the client, after an email failed

Recurring appointments
  repeat ID HOW COUNT           Repeat an appointment, e.g. repeat 12 weekly 8 (8 more)
  repeat ID HOW DATE            ... until a date. HOW: daily, weekly, biweekly, monthly, 3w, 2m
  series                        All recurring appointments
  series ID                     Every date of one of them
  extend ID COUNT|DATE          Add more dates at the end
  move ID DATE TIME following   Move this one and all later ones
  cancel ID following           Cancel this one and all later ones

During and after an appointment
  complete                      Appointments that are over and not yet completed
  complete ID                   Mark as completed; offers to book a follow-up
  followup ID DATE TIME         Book a follow-up for the same client
  followup ID 2w [TIME]         ... in 2 weeks (or 10d, 3m), at the same time unless given
  followup C7 2w                ... for a client by number, counted from the last visit

Conflicts
  conflicts                     Unresolved overlaps
  allow ID ID                   Accept an overlap (for a repeating event, its whole series)

Calendars
  sources                       Calendars and booking sites, with the result of their last check
  add NAME URL busy|requests    Check a web address periodically
  import NAME FILE busy|requests
                                Merge a calendar file; importing the same name again replaces it
  export FILE.ics [DAYS]        Save the merged schedule as a calendar file (default: 90 days)
  enable ID / disable ID        Resume or pause checking a source
  remove ID                     Remove a source and its busy times (its appointments are kept)
  sync                          Ask the server to check every source now

Office hours and booking rules
  hours                         Show the office hours
  hours mon 9-12 1-5            Change a weekday; with several parts for breaks. Or: closed
  hours 2026-12-24 9-12         Change one day only
  hours 2026-12-24..2027-01-01 closed
                                ... or several days, e.g. for a holiday
  hours 2026-12-24 usual        Back to the hours of the weekday
  rules                         Show booking rules
  rules length|notice|horizon N Appointment minutes, minimum notice in minutes, days bookable ahead

  help, quit                    Put names that contain spaces in "quotes".
)";

const char* kNotesHelp = R"(
Activity (administrators only)
  activity [DAYS] [WHO or #ID]  What staff and administrators did and looked at (default: 7 days)

Notes (administrators only, on the administrator's machine)
  notes ID                      Read the notes of an appointment
  note ID                       Write a note, during or after the appointment
  intervention ID               Write about interventions: medication and other treatment
  notes-log                     Who used the notes, and when
  notes-setup                   Make this the machine where notes are kept
)";

const char* kDays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

int number(const std::string& text, const std::string& what, int low = 1, int high = 2147483647) {
    std::string digits = !text.empty() && text[0] == '#' ? text.substr(1) : text;
    char* end = nullptr;
    long long n = std::strtoll(digits.c_str(), &end, 10);
    if (digits.empty() || *end || n < low || n > high) {
        throw UserError(what + " must be a whole number" +
                        (high < 2147483647 ? " from " + std::to_string(low) + " to " + std::to_string(high) : "") + ".");
    }
    return static_cast<int>(n);
}

class App {
public:
    App(Database& db, bool interactive) : db(db), interactive(interactive), color(platform::outputIsTerminal() && !std::getenv("NO_COLOR")) {
        actor = db.query("SELECT session_user AS u").text(0, "u");
        auto all = schedules();
        if (all.empty()) {
            throw UserError(administrator() ? "Your account has no schedule yet. It is added with: QuantaSerene add-administrator"
                                            : "There is no schedule yet. One is added with: QuantaSerene add-administrator");
        }
        setup::checkAdministrators(static_cast<int>(all.size()));
        db.administrator = all[0].id;
    }

    struct Schedule { int id; std::string account, name, page; };
    /// Those that this account may work with: an administrator their own, staff all.
    std::vector<Schedule> schedules() {
        Result r = db.query("SELECT id, account, name, page FROM administrators WHERE id IN (SELECT my_schedules()) ORDER BY id");
        std::vector<Schedule> out;
        for (int i = 0; i < r.rows(); ++i) out.push_back({static_cast<int>(r.integer(i, "id")), r.text(i, "account"), r.text(i, "name"), r.text(i, "page")});
        return out;
    }

    void workOn(const std::string& whose) {
        std::vector<Schedule> found;
        for (const auto& s : schedules()) {
            if (whose == s.account || whose == s.page) { found = {s}; break; }
            if (lower(s.name).find(lower(whose)) != std::string::npos) found.push_back(s);
        }
        if (found.size() != 1) throw UserError((found.empty() ? "No schedule matches \"" : "Several schedules match \"") + whose + "\". See: schedule");
        db.administrator = found[0].id;
    }

    void log(const std::string& action, int entryId = 0, const std::string& detail = "") { logActivity(db, "terminal", action, entryId, detail); }

    std::string user() const { return actor; }

    /// Whether there is a screen and a keyboard to open the menu on.
    bool hasScreen() const {
        return interactive && platform::canDrawOnScreen();
    }
    bool wantsToQuit() const { return quit; }

    void menu() {
        if (!hasScreen()) throw UserError("The menu needs a terminal. Type help for the commands.");
        leave(screenMenu().open());
    }

    void summary() {
        size_t pending = pendingRequests(db).size();
        int conflicts = listConflicts(db, 1).total;
        std::cout << (pending ? paint(theme::kWarningBold, "◆ " + std::to_string(pending) + (pending == 1 ? " request" : " requests"))
                              : paint(theme::kSuccess, "✓ 0 requests"))
                  << " waiting, "
                  << (conflicts ? paint(theme::kDanger, "▲ " + std::to_string(conflicts) + (conflicts == 1 ? " conflict" : " conflicts"))
                                : paint(theme::kSuccess, "0 conflicts"))
                  << " to resolve.\n";
        size_t over = appointmentsToComplete(db).size();
        if (over) {
            std::cout << paint(theme::kAccentBold, "○ " + std::to_string(over))
                      << (over == 1 ? " appointment is" : " appointments are") << " over and not completed. See: complete\n";
        }
        unsent();
    }

    void unsent() {
        for (const auto& e : unsentEmails(db)) {
            mark(e.id);
            std::cout << paint("1;31", "Could not email about #" + std::to_string(e.id)) << " to " << label(e) << " (" << contact(e)
                      << "). Contact the client, then: told " << e.id << "\n";
        }
    }

    /// Runs a command and records it. What cannot be recorded is not done.
    void run(const Args& a) {
        const Record r = describe(a);
        if (r.entryId) checkSchedule(r.entryId);
        // The menu records its pages itself, as they are opened.
        const bool onScreen = hasScreen() && (r.page || lower(a[0]) == "menu");
        if (!r.action.empty() && !onScreen) log(r.action, r.entryId, r.detail);
        try {
            try {
                command(a);
            } catch (const TimeTaken& e) {
                throw UserError(e.what() + openTimes(e.start));
            }
        } catch (const std::exception& e) {
            if (!r.action.empty()) log("not done: " + r.action, r.entryId, e.what());
            throw;
        }
    }

    /// Staff may come across the number of an appointment on another schedule.
    void checkSchedule(int id) {
        Result r = db.query("SELECT a.name, a.account FROM schedule_entries e JOIN administrators a ON a.id = e.administrator_id WHERE e.id = $1 AND a.id <> $2",
                            {id, db.administrator});
        if (r.rows()) throw UserError("#" + std::to_string(id) + " is on the schedule of " + r.text(0, "name") + ". To work on that one: schedule " + r.text(0, "account"));
    }

    /// Records that a page of the menu was opened.
    void viewed(const Args& a) {
        const Record r = describe(a);
        if (!r.action.empty()) log(r.action, r.entryId, r.detail);
    }

    void command(const Args& a) {
        const std::string cmd = lower(a[0]);
        auto need = [&](size_t low, size_t high) {
            if (a.size() - 1 < low || a.size() - 1 > high) throw UserError("That is not how \"" + cmd + "\" is used. Type help to see how.");
        };
        auto id = [&](size_t i = 1) { return number(a[i], "The ID"); };

        if (cmd == "help") { help(std::string(kHelp) + (administrator() ? kNotesHelp : "")); }
        else if (cmd == "menu") { need(0, 0); menu(); }
        else if (cmd == "unsent") { need(0, 0); unsent(); }
        else if (cmd == "list") { need(0, 2); list(a); }
        else if (cmd == "day" || cmd == "week" || cmd == "month") {
            need(0, 1);
            view = cmd;
            shown = a.size() > 1 ? date(a[1]) : localDate(nowInstant());
            browse();
        }
        else if (cmd == "next" || cmd == "prev" || cmd == "today") {
            need(0, cmd == "today" ? 0 : 1);
            int pages = a.size() > 1 ? number(a[1], "The number of pages", 1, 1000) : 1;
            if (cmd == "today") shown = localDate(nowInstant());
            else turn(cmd == "next" ? pages : -pages);
            browse();
        }
        else if (cmd == "pending") { need(0, 0); pending(); }
        else if (cmd == "show") { need(1, 1); show(id()); }
        else if (cmd == "export") { need(1, 2); exportFile(a); }
        else if (cmd == "confirm") { need(1, 3); confirm(a, id()); }
        else if (cmd == "told") { need(1, 1); markClientTold(db, id(), actor); std::cout << "Noted.\n"; }
        else if (cmd == "new") { if (a.size() > 1) need(2, 5); book(a); }
        else if (cmd == "decline") { need(1, 1); remove(id(), cmd); }
        else if (cmd == "cancel") {
            need(1, 2);
            if (a.size() == 2) return remove(id(), cmd);
            wantFollowing(a[2]);
            int n = cancelSeries(db, id(), actor);
            std::cout << n << (n == 1 ? " appointment was" : " appointments were") << " cancelled. Tell the client: " << contact(entry(id())) << "\n";
        }
        else if (cmd == "repeat") { need(3, 3); repeat(a, id()); }
        else if (cmd == "extend") { need(2, 2); added(extendSeries(db, id(), limit(a[2]), actor), id()); }
        else if (cmd == "series") { need(0, 1); series(a); }
        else if (cmd == "complete") { need(0, 1); complete(a); }
        else if (cmd == "open") { need(0, 2); openList(a); }
        else if (cmd == "clients") { clients(a); }
        else if (cmd == "schedule") {
            if (a.size() > 1) {
                std::string whose;
                for (size_t i = 1; i < a.size(); ++i) whose += (i > 1 ? " " : "") + a[i];
                workOn(whose);
            }
            for (const auto& s : schedules()) {
                std::cout << (s.id == db.administrator ? "* " : "  ") << pad(s.account, 14) << pad(s.name, 28) << "booking page /" << s.page << "\n";
            }
        }
        else if (cmd == "client") { need(1, 1); client(clientArg(a[1])); }
        else if (cmd == "sameclient") {
            need(2, 2);
            const int keep = clientArg(a[1]), other = clientArg(a[2]), n = joinClients(db, keep, other, actor);
            std::cout << clientNumber(other) << " is now " << clientNumber(keep) << ", with " << n << " more appointment" << (n == 1 ? "" : "s") << ".\n";
        }
        else if (cmd == "newclient") { need(1, 1); const int added = separateClient(db, id(), actor); std::cout << "The client of #" << id() << " is now " << clientNumber(added) << ".\n"; }
        else if (cmd == "activity") { need(0, 2); activity(a); }
        else if (cmd == "notes" || cmd == "note" || cmd == "intervention") {
            mustBeAdministrator();
            if (a.size() > 2) throw UserError("For privacy, notes are not taken from the command line, which the shell remembers. Leave out the text.");
            need(1, 1);
            if (cmd == "notes") notes(id());
            else writeNote(id(), cmd == "note" ? NoteSection::General : NoteSection::Interventions);
        }
        else if (cmd == "notes-log") { need(0, 0); openNotes(0); std::cout << accessLog(); }
        else if (cmd == "notes-setup") { need(0, 0); setUpNotes(); }
        else if (cmd == "followup") {
            need(2, 3);
            const Args when(a.begin() + 2, a.end());
            if (isClientNumber(a[1])) followUpFor(clientArg(a[1]), when);
            else followUp(id(), when);
        }
        else if (cmd == "reopen") { need(1, 1); reopenAppointment(db, id(), actor); done(id()); }
        else if (cmd == "move") {
            need(3, 4);
            Instant when = dateTime(a[2], a[3]);
            if (a.size() == 5) {
                wantFollowing(a[4]);
                moved(moveSeries(db, id(), when, actor), id());
            } else {
                bool emailed = moveAppointment(db, id(), when, actor, Scope::AnyEntry);
                done(id());
                tell(id(), emailed);
                if (!entry(id()).frequency.empty()) std::cout << "Only this one was moved. For later ones too, add: following\n";
            }
        }
        else if (cmd == "conflicts") { need(0, 0); conflicts(); }
        else if (cmd == "allow") { need(2, 2); allowOverlap(db, id(1), id(2), actor); std::cout << "Overlap accepted.\n"; }
        else if (cmd == "sources") { need(0, 0); sources(); }
        else if (cmd == "add") { need(3, 3); addSource(a); }
        else if (cmd == "import") { need(3, 3); importFile(a); }
        else if (cmd == "enable" || cmd == "disable") { need(1, 1); enable(id(), cmd == "enable"); }
        else if (cmd == "remove") { need(1, 1); removeSource(id()); }
        else if (cmd == "sync") {
            need(0, 0);
            int n = db.query("UPDATE calendar_sources SET sync_requested = true WHERE enabled AND administrator_id = $1", {db.administrator}).affected();
            std::cout << "The server will check " << n << (n == 1 ? " source" : " sources") << " within a few seconds. See: sources\n";
        }
        else if (cmd == "hours") { hours(a); }
        else if (cmd == "rules") { need(0, 2); rules(a); }
        else throw UserError("Unknown command \"" + a[0] + "\". Type help for the list.");
    }

private:
    Database& db;
    bool interactive, color;
    struct Record {
        std::string action, detail;
        int entryId = 0;
        bool page = false;  ///< only shows something, on a page of the menu if there is a screen
    };

    /// How a command appears in the record of activity.
    static Record describe(const Args& a) {
        enum Subject { Nothing, Entry, Other };
        struct Kind { const char* action; Subject first; bool page; };
        static const std::map<std::string, Kind> kinds = {
            {"day", {"viewed the day calendar", Nothing, true}}, {"week", {"viewed the week calendar", Nothing, true}},
            {"month", {"viewed the month calendar", Nothing, true}}, {"next", {"turned the calendar forward", Nothing, true}},
            {"prev", {"turned the calendar back", Nothing, true}}, {"today", {"viewed the calendar of today", Nothing, true}},
            {"list", {"listed the schedule", Nothing, false}}, {"open", {"viewed open times", Nothing, false}},
            {"client", {"viewed a client and their appointments", Nothing, false}}, {"clients", {"viewed clients and their contact details", Nothing, false}}, {"pending", {"viewed the requests", Nothing, false}},
            {"show", {"viewed an appointment or event", Entry, false}}, {"conflicts", {"viewed the conflicts", Nothing, false}},
            {"series", {"viewed recurring appointments", Entry, false}}, {"sources", {"viewed the calendars", Nothing, false}},
            {"activity", {"viewed the record of activity", Nothing, false}}, {"export", {"exported the schedule to a file", Nothing, false}},
            {"new", {"booked an appointment", Nothing, false}}, {"confirm", {"confirmed a request", Entry, false}},
            {"decline", {"declined a request", Entry, false}}, {"cancel", {"cancelled an appointment", Entry, false}},
            {"move", {"moved an appointment", Entry, false}}, {"reopen", {"reopened an appointment", Entry, false}},
            {"told", {"noted that the client was told", Entry, false}}, {"repeat", {"repeated an appointment", Entry, false}},
            {"extend", {"extended a series", Entry, false}}, {"complete", {"completed an appointment", Entry, false}},
            {"followup", {"booked a follow-up", Entry, false}}, {"allow", {"accepted an overlap", Entry, false}},
            {"add", {"added an online calendar", Nothing, false}}, {"import", {"imported a calendar file", Nothing, false}},
            {"enable", {"resumed a calendar", Other, false}}, {"disable", {"paused a calendar", Other, false}},
            {"remove", {"removed a calendar", Other, false}}, {"sync", {"asked to check the calendars", Nothing, false}},
            {"hours", {"changed the office hours", Nothing, false}}, {"rules", {"viewed or changed the booking rules", Nothing, false}},
            {"notes", {"asked for notes", Entry, false}}, {"note", {"asked to write a note", Entry, false}},
            {"intervention", {"asked to write about interventions", Entry, false}}, {"notes-log", {"asked for the access log of the notes", Nothing, false}},
            {"notes-setup", {"set up the notes", Nothing, false}},
            {"schedule", {"looked at or chose a schedule", Nothing, false}}, {"sameclient", {"joined two clients", Entry, false}},
            {"newclient", {"separated a client", Entry, false}},
        };
        Record r;
        const std::string cmd = lower(a[0]);
        auto k = kinds.find(cmd);
        if (k == kinds.end()) return r;
        r.action = k->second.action;
        r.page = k->second.page;
        size_t rest = 1;
        if (k->second.first == Entry && a.size() > 1) {
            const std::string digits = a[1][0] == '#' ? a[1].substr(1) : a[1];
            if (!digits.empty() && digits.size() < 10 && digits.find_first_not_of("0123456789") == std::string::npos) {
                r.entryId = std::atoi(digits.c_str());
                rest = 2;
            }
        }
        if (cmd == "complete" && a.size() == 1) r.action = "viewed appointments that are over";
        if ((cmd == "hours" || cmd == "rules") && a.size() == 1) r.action = cmd == "hours" ? "viewed the office hours" : "viewed the booking rules";
        // Never the text of a note, nor addresses, which can contain a password.
        if (cmd == "note" || cmd == "intervention" || cmd == "notes") return r;
        for (size_t i = rest; i < a.size(); ++i) {
            if (cmd == "add" && i == 2) continue;
            r.detail += (r.detail.empty() ? "" : " ") + a[i];
        }
        return r;
    }

    std::string actor;
    std::string view = "day";  ///< the calendar that next and prev turn
    Date shown = localDate(nowInstant());
    bool quit = false;
    std::unique_ptr<NotesStore> notesStore;  ///< on the administrator's machine, once needed
    std::optional<PrivateKey> unlocked;
    Instant unlockedUntil = 0;
    const int lockSeconds = lockTime();
    std::unique_ptr<StaffMenu> menuScreen;
    StaffMenu::Captured* capturing = nullptr;
    int columns = 80;  ///< of the screen that is printed for
    std::ostringstream captured;

    StaffMenu& screenMenu() {
        if (!menuScreen) {
            StaffMenu::Tools tools;
            tools.run = [this](const Args& a) { run(a); };
            tools.ask = [this](const std::string& question) { return ask(question); };
            tools.viewed = [this](const Args& a) { viewed(a); };
            tools.date = [](const std::string& text) { return date(text); };
            tools.capture = [this](const Args& a) { return capture(a); };
            tools.schedules = [this] {
                std::vector<StaffMenu::Tools::Schedule> out;
                for (const auto& s : schedules()) {
                    Database theirs = db.on(s.id);
                    out.push_back({s.id, s.name, static_cast<int>(pendingRequests(theirs).size()) + listConflicts(theirs, 1).total});
                }
                return out;
            };
            tools.workOn = [this](int id) { db.administrator = id; log("chose this schedule"); };
            tools.currentSession = [this] {
                // And for a quarter of an hour afterwards, to finish writing.
                Result r = db.query("SELECT id FROM schedule_entries WHERE administrator_id = $1 AND kind = 'appointment' AND status IN ('confirmed', 'completed') "
                                    "AND starts_at <= now() AND ends_at > now() - interval '15 minutes' ORDER BY starts_at DESC LIMIT 1", {db.administrator});
                return r.rows() ? static_cast<int>(r.integer(0, "id")) : 0;
            };
            tools.administrator = [this] { return administrator(); };
            tools.hasNotes = [this] { return administrator() && ownNotesHere(); };
            tools.openNotes = [this](int id) { openNotes(id); };
            tools.notesPages = [this](int id) { return notesPages(id); };
            tools.pageOfSession = [this](int id) { return pageOfSession(id); };
            tools.saveNote = [this](int id, NoteSection section, const std::string& text) { saveNote(id, section, text); };
            tools.accessLog = [this] { return accessLog(); };
            tools.lockNotes = [this] { lockNotes(); };
            tools.unlockAgain = [this] { return tryUnlock("Locked. Passphrase for the notes, to go on writing:"); };
            tools.lockSeconds = lockSeconds;
            menuScreen.reset(new StaffMenu(db, tools, actor, color));
        }
        return *menuScreen;
    }

    void leave(StaffMenu::Exit how) {
        quit = how == StaffMenu::Exit::Quit;
        if (!quit) std::cout << "Type menu to go back to the menu, or help for the commands.\n";
    }

    /// Runs a command with its output collected instead of shown.
    StaffMenu::Captured capture(const Args& a) {
        StaffMenu::Captured out;
        captured.str("");
        struct Redirect {
            App& app;
            std::streambuf* before;
            ~Redirect() { std::cout.rdbuf(before); app.capturing = nullptr; app.columns = 80; }
        } redirect{*this, std::cout.rdbuf(captured.rdbuf())};
        capturing = &out;
        columns = menuScreen ? menuScreen->width() : 80;
        command(a);  // a page of the menu, which is recorded when it is opened and not each time it is drawn
        out.text = captured.str();
        return out;
    }

    /// Notes that the line about to be printed is about this ID, so that it can be opened.
    void mark(int id) const {
        if (!capturing) return;
        const std::string text = captured.str();
        capturing->rows.push_back({static_cast<int>(std::count(text.begin(), text.end(), '\n')), id});
    }

    std::string paint(const char* code, const std::string& s) const { return color ? std::string("\033[") + code + "m" + s + "\033[0m" : s; }

    /// Columns are for a screen of 80, and get wider with it.
    int wide(int width) const { return width * columns / 80; }
    std::string pad(const std::string& s, int width) const { return fit(s, std::max(wide(width), displayWidth(s) + 1)); }
    /// For lines that belong to the one with a number above them.
    std::string under() const { return std::string(2 + wide(7), ' '); }

    static std::string contact(const Entry& e) {
        if (e.phone.empty() && e.email.empty()) return "no contact details given";
        return e.phone + (e.phone.empty() || e.email.empty() ? "" : ", ") + e.email;
    }

    static Date date(const std::string& raw) {
        std::string text = lower(trim(raw));
        Date today = localDate(nowInstant());
        if (text == "today") return today;
        if (text == "tomorrow") return addDays(today, 1);
        if (text.size() > 1 && text[0] == '+') {
            if (auto f = parseFrequency(text.substr(1))) return step(today, *f, 1);
        }
        auto d = parseTypedDate(text.size() == 7 && text[4] == '-' ? text + "-01" : text);
        if (!d) {
            throw UserError(std::string("Give the date as YYYY-MM-DD or ") + (dateStyle().dayFirst ? "DD/MM/YYYY" : "MM/DD/YYYY") +
                            ", tomorrow, or how far ahead: +10d, +6w, +3m.");
        }
        return *d;
    }

    static std::string label(const Entry& e) {
        if (!e.appointment) return e.title.empty() ? "Busy" : e.title;
        std::string who = e.name.empty() ? "(no name given)" : e.name;
        return e.title.empty() ? who : who + " · " + e.title;
    }

    std::string statusText(const Entry& e) const {
        const std::string s = e.appointment ? e.status : "busy";
        const std::string icon = s == "pending" ? "◆ " : s == "confirmed" ? "● " : s == "completed" ? "✓ " : s == "busy" ? "◌ " : "✕ ";
        const char* code = s == "pending" ? theme::kWarning : s == "confirmed" ? theme::kSuccess : theme::kMuted;
        return paint(code, pad(icon + s, 13));
    }

    void line(const Entry& e, const std::string& when, size_t width) const {
        mark(e.id);
        std::cout << "  " << paint(theme::kAccent, pad("#" + std::to_string(e.id), 7)) << pad(when, width) << statusText(e) << label(e)
                  << paint("2", (e.clientId ? " " + clientNumber(e.clientId) : "") + (e.frequency.empty() ? "" : "  (" + parseFrequency(e.frequency)->label() + ")") + "  [" + e.origin + "]")
                  << (e.conflict ? "  " + paint(theme::kDangerBadge, " ▲ CONFLICT ") : "")
                  << (e.contested ? paint(theme::kWarningBold, "  ◆ SAME TIME") : "")
                  << (e.siteTime ? paint(theme::kWarning, "  SITE NOW SHOWS " + formatDateTime(e.siteTime)) : "")
                  << (e.missing ? paint(theme::kWarning, "  NO LONGER ON SITE") : "") << "\n";
    }

    Entry entry(int id) {
        auto e = findEntry(db, id);
        if (!e) throw UserError("There is no entry #" + std::to_string(id) + ".");
        return *e;
    }

    void done(int id) {
        Entry e = entry(id);
        std::cout << "#" << id << " is " << e.status << ": " << label(e) << ", " << formatDateTime(e.start) << "\n";
        if (e.conflict) std::cout << paint("1;31", "It overlaps another entry.") << " See: show " << id << "\n";
    }

    static Instant dateTime(const std::string& day, const std::string& time) {
        std::string clock = time.size() == 4 && time[1] == ':' ? "0" + time : time;
        auto when = parseDateTime(isoDate(date(day)) + "T" + clock);
        if (!when) throw UserError("Give the time as a 24-hour time, e.g. 14:30.");
        return *when;
    }

    static void wantFollowing(const std::string& word) {
        if (lower(word) != "following") throw UserError("To include all later ones, end with: following");
    }

    /// What is still open on the day someone tried to use.
    std::string openTimes(Instant t) {
        const Settings s = staffSettings();
        std::string out;
        auto slots = loadAvailability(db, s, localDate(t), 1).at(0);  // a copy: the temporary does not outlive this line
        for (Instant open : slots) out += (out.empty() ? "" : ", ") + formatTime(open);
        return out.empty() ? " Nothing is open that day." : "\nOpen that day: " + out;
    }

    void tell(int id, bool emailed, size_t emails = 1) {
        Entry e = entry(id);
        std::cout << (emailed ? "The server is emailing " + e.email + (emails > 1 ? ", once for each appointment.\n" : ".\n") : "Tell the client: " + contact(e) + "\n");
    }

    /// Asks for one line. Empty when there is nobody to ask.
    std::string ask(const std::string& question) {
        if (!canAsk()) return "";
        std::cout << question << " " << std::flush;
        std::string answer;
        platform::readLine(answer);
        return trim(answer);
    }
    bool canAsk() const { return interactive || platform::inputIsTerminal(); }

    void book(const Args& a) {
        NewAppointment n;
        if (a.size() > 2) n.start = dateTime(a[1], a[2]);
        if (a.size() > 3) {
            n.name = a[3];
            for (size_t i = 4; i < a.size(); ++i) (a[i].find('@') == std::string::npos ? n.phone : n.email) = a[i];
        } else {
            if (!canAsk()) throw UserError("Give the date, time and client name.");
            if (n.start) std::cout << "New appointment on " << formatDateTime(n.start) << "\n";
            n.name = ask("Client name, or number such as C7 (Enter for none):");
            if (n.name.empty()) throw UserError("Nothing was booked.");
            if (!isClientNumber(n.name)) {
                n.phone = ask("Phone (or Enter):");
                n.email = ask("Email (or Enter):");
            }
            n.title = ask("For (or Enter):");
            if (!n.start) {
                std::istringstream words(ask("Date and time, e.g. 2027-01-31 14:30:"));
                std::string day, time;
                words >> day >> time;
                n.start = dateTime(day, time);
            }
        }
        n.name = oneLine(n.name, 200);
        n.title = oneLine(n.title, 300);
        n.phone = oneLine(n.phone, 60);
        n.email = oneLine(n.email, 254);
        if (!n.phone.empty() && !validPhone(n.phone)) throw UserError("\"" + n.phone + "\" is not a phone number. Put names with spaces in \"quotes\".");
        if (!n.email.empty() && !validEmail(n.email)) throw UserError("\"" + n.email + "\" is not an email address.");
        const bool byNumber = isClientNumber(n.name);
        Booked b = byNumber ? bookForClient(db, clientArg(n.name), n.start, n.title, actor) : bookAppointment(db, n, actor);
        log("booked this appointment", b.id, formatDateTime(n.start));
        done(b.id);
        const Entry booked = entry(b.id);
        if (!withinHours(loadSettings(db), booked.start, booked.end)) std::cout << paint("33", "This is outside the office hours.") << "\n";
        const int known = booked.clientAppointments - 1;
        if (known == 0) std::cout << "A new client, with the number " << clientNumber(booked.clientId) << ".\n";
        else if (!byNumber) {
            std::cout << "Recognised as client " << clientNumber(booked.clientId) << ", who has " << known << (known == 1 ? " other appointment" : " other appointments")
                      << ". If it is somebody else: newclient " << b.id << "\n";
        }
        tell(b.id, b.emailed);
    }

    static Limit limit(const std::string& text) {
        Limit l;
        if (text.find('-') != std::string::npos) l.until = date(text);
        else l.count = number(text, "The number of appointments", 1, 104);
        return l;
    }

    void repeat(const Args& a, int id) {
        auto f = parseFrequency(a[2]);
        if (!f) throw UserError("Say how often: daily, weekly, biweekly, monthly, or e.g. 3w for every 3 weeks.");
        added(repeatAppointment(db, id, *f, limit(a[3]), actor), id);
    }

    void dates(const std::vector<Occurrence>& list) {
        for (const auto& o : list) {
            std::cout << "  " << pad("#" + std::to_string(o.id), 7) << formatDateYear(localDate(o.start)) << ", " << formatTime(o.start);
            if (o.blocker) std::cout << paint("1;31", "  taken by #" + std::to_string(o.blocker));
            std::cout << "\n";
        }
    }

    void added(const SeriesChange& c, int id) {
        std::cout << c.done.size() << (c.done.size() == 1 ? " appointment was added:\n" : " appointments were added:\n");
        dates(c.done);
        if (!c.blocked.empty()) {
            std::cout << "These could not be confirmed. Choose another time with: confirm " << c.blocked[0].id << " DATE TIME, or decline them.\n";
            dates(c.blocked);
        }
        if (!c.done.empty()) tell(id, c.emailed, c.done.size());
    }

    void moved(const SeriesChange& c, int id) {
        std::cout << c.done.size() << (c.done.size() == 1 ? " appointment was moved:\n" : " appointments were moved:\n");
        dates(c.done);
        if (!c.blocked.empty()) {
            std::cout << "These stay at their old time, because the new one is taken:\n";
            dates(c.blocked);
        }
        tell(id, c.emailed, c.done.size());
    }

    void series(const Args& a) {
        if (a.size() == 2) {
            for (const auto& e : seriesOf(db, number(a[1], "The ID"))) line(e, formatDateTime(e.start), 23);
            return;
        }
        auto all = listSeries(db);
        if (all.empty()) std::cout << "No recurring appointments. To make one: repeat ID weekly 8\n";
        for (const auto& s : all) {
            mark(s.next.id);
            std::cout << "  " << pad(label(s.next), 28) << pad(parseFrequency(s.next.frequency)->label(), 16) << "next #" << pad(std::to_string(s.next.id), 6)
                      << pad(formatDateTime(s.next.start), 23) << s.remaining << " left, until " << formatDateYear(localDate(s.last)) << "\n";
        }
    }

    void complete(const Args& a) {
        if (a.size() == 1) {
            auto list = appointmentsToComplete(db);
            if (list.empty()) std::cout << "Every past appointment is completed.\n";
            for (const auto& e : list) line(e, formatDateTime(e.start), 23);
            return;
        }
        int id = number(a[1], "The ID");
        completeAppointment(db, id, actor);
        std::cout << "#" << id << " is completed: " << label(entry(id)) << "\n";
        if (administrator() && ownNotesHere()) std::cout << "To write notes about it: note " << id << "\n";
        while (true) {
            std::istringstream words(ask("Follow-up (e.g. 2w, or 2027-01-31 14:30, or Enter for none):"));
            Args when;
            for (std::string w; words >> w;) when.push_back(w);
            if (when.empty()) return;
            try {
                return followUp(id, when);
            } catch (const TimeTaken& e) {
                std::cout << e.what() << openTimes(e.start) << "\n";
            } catch (const UserError& e) {
                std::cout << e.what() << "\n";
            }
        }
    }

    /// How long the notes stay open while nobody does anything.
    static int lockTime() {
        const char* v = std::getenv("NOTES_LOCK_SECONDS");
        const int n = v ? std::atoi(v) : 0;
        return n >= 1 && n <= 3600 ? n : 3600;
    }

    bool administrator() { return isAdministrator(db); }

    void mustBeAdministrator() {
        if (!administrator()) throw UserError("Only administrators have access to notes.");
    }

    /// Each administrator has their own notes, for their own schedule.
    bool ownNotesHere() { return NotesStore::isHere() && NotesStore::administrator() == actor; }

    void recordNotes(const std::string& what, int id = 0) {
        notesStore->archive().record(actor, what, id);
        log("notes: " + what, id);
    }

    NotesStore& store() {
        mustBeAdministrator();
        if (NotesStore::isHere() && !ownNotesHere()) throw UserError("The notes on this machine belong to " + NotesStore::administrator() + ". Each administrator has their own.");
        if (!NotesStore::isHere()) throw UserError("Notes are kept, and can be used, only on the administrator's machine. If this is it, start with: notes-setup");
        if (!notesStore) notesStore.reset(new NotesStore);
        return *notesStore;
    }

    bool tryUnlock(const std::string& question) {
        NotesStore& here = store();
        unlocked = PrivateKey::unlock(here.keys(), readSecret(question));
        if (!unlocked) {
            recordNotes("entered a wrong passphrase");
            std::cout << "That is not the passphrase.\n";
            if (!std::cin) throw UserError("The notes stay locked.");
            return false;
        }
        unlockedUntil = nowInstant() + lockSeconds;
        return true;
    }

    /// Asks for the passphrase if the notes are locked, and records the access: to the notes
    /// of an appointment, or to the access log itself if `id` is 0.
    void openNotes(int id) {
        store();
        if (id) entry(id);
        if (unlocked && nowInstant() >= unlockedUntil) lockNotes();
        if (!unlocked && !tryUnlock("Passphrase for the notes:")) throw UserError("The notes stay locked.");
        recordNotes(id ? "opened the notes" : "read the access log of the notes", id);
        std::string others;
        if (id) for (const auto& e : appointmentsOf(db, entry(id).clientId)) if (e.id != id) others += " #" + std::to_string(e.id);
        if (!others.empty()) recordNotes("opened earlier notes of the same client," + others);
    }

    const PrivateKey& key() {
        if (!unlocked) throw UserError("The notes are locked.");
        unlockedUntil = nowInstant() + lockSeconds;
        return *unlocked;
    }

    void lockNotes() {
        unlocked.reset();
        shownNotes = ClientNotes();
    }

    /// The client's appointments and the notes about them. Kept while the notes are open, so
    /// that each is decrypted once and not every time the page is drawn.
    struct ClientNotes { int id = 0; std::vector<Entry> sessions; std::vector<Note> notes; };
    ClientNotes shownNotes;
    const ClientNotes& readNotes(int id) {
        const PrivateKey& open = key();
        if (shownNotes.id != id) {
            ClientNotes r;
            r.sessions = appointmentsOf(db, entry(id).clientId);
            std::vector<int> ids;
            for (const auto& e : r.sessions) ids.push_back(e.id);
            r.notes = store().archive().read(ids, open);
            r.id = id;
            shownNotes = r;
        }
        return shownNotes;
    }

    /// The notes about one appointment by section, the most recent first.
    std::vector<std::string> notesOf(const ClientNotes& r, int entryId) {
        std::vector<std::string> out;
        for (NoteSection section : {NoteSection::General, NoteSection::Interventions}) {
            bool any = false;
            for (auto n = r.notes.rbegin(); n != r.notes.rend(); ++n) {
                if (n->section != section || n->entryId != entryId) continue;
                if (!out.empty()) out.push_back("");
                if (!any) out.push_back(paint("1", section == NoteSection::Interventions ? "Interventions" : "Notes"));
                any = true;
                out.push_back("  " + formatDateTime(n->at) + paint("2", "  " + n->author));
                std::istringstream lines(n->text);
                for (std::string l; std::getline(lines, l);) out.push_back("    " + l);
            }
        }
        return out;
    }

    /// The sessions that have a page, the most recent first: those with notes, and the one
    /// that was opened.
    std::vector<Entry> sessionsWithNotes(const ClientNotes& r) {
        std::vector<Entry> out;
        for (const auto& e : r.sessions) {
            if (e.id == r.id || std::any_of(r.notes.begin(), r.notes.end(), [&](const Note& n) { return n.entryId == e.id; })) out.push_back(e);
        }
        return out;
    }

    int pageOfSession(int id) {
        const auto all = sessionsWithNotes(readNotes(id));
        return static_cast<int>(std::find_if(all.begin(), all.end(), [&](const Entry& e) { return e.id == id; }) - all.begin());
    }

    Pages notesPages(int id) {
        const ClientNotes& r = readNotes(id);
        const auto all = sessionsWithNotes(r);
        Pages out;
        for (const auto& e : all) {
            const Date day = localDate(e.start);
            out.push_back({std::to_string(out.size() + 1) + " of " + std::to_string(all.size()) + "  " + formatDateYear(day) + "  #" +
                               std::to_string(e.id) + (e.id == id ? ", this session" : "") + "  " + e.name + " " + clientNumber(e.clientId),
                           notesOf(r, e.id)});
        }
        return out;
    }

    void saveNote(int id, NoteSection section, const std::string& text) {
        NotesStore& here = store();
        here.archive().add(db, id, section, text, actor);
        shownNotes = ClientNotes();
        recordNotes(section == NoteSection::Interventions ? "wrote about interventions" : "wrote a note", id);
    }

    std::string accessLog() {
        std::ostringstream out;
        for (const auto& a : store().archive().accessLog(key())) {
            const Date d = localDate(a.at);
            out << "  " << pad(formatNumericDate(d) + " " + formatTime(a.at), 21) << pad(a.who, 16) << a.what << (a.entryId ? " of #" + std::to_string(a.entryId) : "") << "\n";
        }
        return out.str();
    }

    void notes(int id) {
        openNotes(id);
        // On the screen, so that nothing stays behind in the terminal's history.
        if (hasScreen()) leave(screenMenu().openNotes(id));
        else {
            for (const auto& p : notesPages(id)) {
                std::cout << paint("1", p.title) << "\n\n";
                for (const auto& l : p.lines) std::cout << l << "\n";
                std::cout << (p.lines.empty() ? "No notes yet\n\n" : "\n");
            }
        }
    }

    void writeNote(int id, NoteSection section) {
        store();
        checkCanAddNote(db, id);
        openNotes(id);
        if (hasScreen()) return leave(screenMenu().writeNote(id, section));
        if (platform::inputIsTerminal()) throw UserError("Start the application without a command, and write the note there.");
        saveNote(id, section, std::string(std::istreambuf_iterator<char>(std::cin), std::istreambuf_iterator<char>()));
        std::cout << "The note was saved.\n";
    }

    void setUpNotes() {
        mustBeAdministrator();
        if (NotesStore::isHere()) {
            store();
            std::cout << "Notes are already kept on this machine, in " << NotesStore::directory() << ".\n";
        } else {
            std::cout << "Notes will be kept in " << NotesStore::directory() << " on this machine and nowhere else.\n"
                         "Choose a passphrase for using them. If it is lost, nobody can open the notes again.\n";
            const std::string passphrase = readSecret("Passphrase (at least 12 characters):");
            if (passphrase.size() < 12 || passphrase.size() > 1000) throw UserError("The passphrase must have at least 12 characters.");
            if (readSecret("Again:") != passphrase) throw UserError("The two are not the same. Nothing was set up.");
            std::cout << "Setting up the notes database...\n" << std::flush;
            NotesStore::create(passphrase, actor);
            std::cout << "Done. These are the only copies of the notes: see the README about backups.\n";
        }
        NotesStore& here = store();
        recordNotes("set up the notes, or looked whether they are");
        if (here.archive().size()) std::cout << here.archive().size() << " notes are kept on this machine.\n";
    }

    /// `when` is DATE TIME, or a distance such as 2w with an optional time.
    Instant whenFrom(Instant from, const Args& when) {
        if (auto f = parseFrequency(when[0])) {
            const Date day = step(localDate(from), *f, 1);
            return when.size() > 1 ? dateTime(isoDate(day), when[1]) : localInstant(day, minuteOfDay(from));
        }
        if (when.size() != 2) throw UserError("Give a date and a time, e.g. 2027-01-31 14:30, or how far ahead, e.g. 2w.");
        return dateTime(when[0], when[1]);
    }

    void followUp(int id, const Args& when) {
        const Instant start = whenFrom(entry(id).start, when);
        Booked b = bookFollowUp(db, id, start, actor);
        log("booked this follow-up of #" + std::to_string(id), b.id, formatDateTime(start));
        done(b.id);
        tell(b.id, b.emailed);
    }

    /// The client's other times, numbered for use with confirm.
    void alternates(const std::vector<AlternateTime>& list, const std::string& indent) {
        if (list.empty()) return;
        std::cout << indent << "Or";
        for (size_t i = 0; i < list.size(); ++i) {
            std::string text = std::to_string(i + 1) + ") " + formatDateTime(list[i].start);
            std::cout << "  " << (list[i].open ? text : paint("2", text + " (not open)"));
        }
        std::cout << "\n";
    }

    void confirm(const Args& a, int id) {
        std::optional<Instant> start;
        if (a.size() == 3) {
            auto list = alternateTimes(db, {id})[id];
            if (list.empty()) throw UserError("The client of #" + std::to_string(id) + " gave no alternate times. Use: confirm " + std::to_string(id) + " DATE TIME");
            start = list[number(a[2], "The alternate", 1, list.size()) - 1].start;
        } else if (a.size() == 4) {
            start = dateTime(a[2], a[3]);
        }
        bool emailed = confirmAppointment(db, id, actor, start);
        Entry e = entry(id);
        std::cout << "#" << id << " is confirmed: " << label(e) << ", " << formatDateTime(e.start) << "\n";
        tell(id, emailed);
        auto others = overlapping(db, id);
        if (others.empty()) return;
        std::cout << "These overlap it and need another time, or declining:\n";
        for (const auto& o : others) {
            line(o, formatDateTime(o.start), 23);
            std::cout << under() << "Contact " << contact(o) << "\n";
            alternates(alternateTimes(db, {o.id})[o.id], under());
        }
    }

    /// Prints the current calendar.
    void calendar() {
        ViewStyle style;
        style.color = color;
        style.now = nowInstant();
        style.today = localDate(style.now);
        style.dayStart = config().dayStart;
        style.dayEnd = config().dayEnd;
        Date first = view == "day" ? shown : view == "week" ? weekStart(shown) : weekStart(monthStart(shown));
        Date end = view == "day" ? addDays(shown, 1) : view == "week" ? addDays(first, 7) : monthGridEnd(shown);
        auto entries = mergedSchedule(db, localInstant(first, 0), localInstant(end, 0));
        Settings s = loadSettings(db);
        std::cout << (view == "day" ? dayView(shown, entries, s, style) : view == "week" ? weekView(shown, entries, s, style) : monthView(shown, entries, s, style));
    }

    void turn(int pages) {
        Date to = view == "day" ? addDays(shown, pages) : view == "week" ? addDays(shown, 7 * pages) : addMonths(shown, pages);
        if (to.year < 1971 || to.year > 2199) throw UserError("The calendar ends there.");
        shown = to;
    }

    /// Opens the calendar on the screen, or prints it if there is none.
    void browse() {
        if (!hasScreen()) return calendar();
        leave(screenMenu().openCalendar(view, shown));
    }

    void list(const Args& a) {
        Date first = a.size() > 1 ? date(a[1]) : localDate(nowInstant());
        int days = a.size() > 2 ? number(a[2], "The number of days", 1, 366) : 7;
        auto list = mergedSchedule(db, localInstant(first, 0), localInstant(addDays(first, days), 0));
        for (int i = 0; i < days; ++i) {
            Date day = addDays(first, i);
            Instant from = localInstant(day, 0), to = localInstant(addDays(day, 1), 0);
            std::cout << paint("1", formatLongDate(day)) << "\n";
            bool any = false;
            for (const auto& e : list) {
                if (e.end <= from || e.start >= to) continue;
                any = true;
                // An entry crossing midnight is shown on each day with that day's part of it.
                line(e, formatRange(std::max(e.start, from), std::min(e.end, to)), 22);
            }
            if (!any) std::cout << paint("2", "  Nothing scheduled") << "\n";
        }
    }

    void pending() {
        auto list = pendingRequests(db);
        if (list.empty()) std::cout << "No requests are waiting.\n";
        std::vector<int> ids;
        for (const auto& e : list) ids.push_back(e.id);
        auto others = alternateTimes(db, ids);
        for (const auto& e : list) {
            line(e, formatDateTime(e.start), 23);
            std::cout << under() << "Contact " << contact(e);
            if (!e.callbackTime.empty()) std::cout << "  Best time to call: " << e.callbackTime;
            std::cout << "\n";
            alternates(others[e.id], under());
        }
    }

    void show(int id) {
        Entry e = entry(id);
        auto field = [&](const std::string& name, const std::string& value) {
            if (value.empty()) return;
            std::string indented;
            for (char c : value) { indented += c; if (c == '\n') indented += std::string(2 + wide(11), ' '); }
            std::cout << "  " << paint(theme::kMuted, pad(name, 11)) << indented << "\n";
        };
        std::cout << paint(theme::kHeading, "✦ #" + std::to_string(id) + "  " + label(e)) << "\n"
                  << "  " << theme::rule(std::max(1, columns - 4), color) << "\n";
        field("When", formatLongDate(localDate(e.start)) + ", " + formatRange(e.start, e.end));
        field("Status", e.appointment ? e.status : "busy");
        if (e.appointment) field("Client", clientNumber(e.clientId) + (e.clientAppointments > 1 ? ", with " + std::to_string(e.clientAppointments) + " appointments" : ""));
        field("Phone", e.phone);
        field("Email", e.email);
        field("Best time", e.callbackTime);
        field(e.origin == "Staff" ? "About" : "Message", e.notes);
        if (!e.frequency.empty()) field("Repeats", parseFrequency(e.frequency)->label() + ". All dates: series " + std::to_string(id));
        if (e.followUpOf) field("Follow-up", "of #" + std::to_string(e.followUpOf));
        for (const auto& f : followUpsOf(db, id)) field("Follow-up", "#" + std::to_string(f.id) + ", " + formatDateTime(f.start) + ", " + f.status);
        if (e.siteTime) field("Note", "The booking site now shows " + formatDateTime(e.siteTime) + ". Clients cannot move appointments: check with them.");
        field("Source", e.origin + (e.missing ? " (no longer listed there)" : ""));
        if (e.status == "pending") alternates(alternateTimes(db, {id})[id], "  ");
        auto others = overlapping(db, id);
        if (!others.empty()) std::cout << paint("1;31", "  Same time") << "\n";
        for (const auto& o : others) line(o, formatDateTime(o.start), 23);
        auto history = entryHistory(db, id);
        if (!history.empty()) std::cout << "  History\n";
        for (const auto& h : history) std::cout << "    " << pad(formatDateTime(h.at), 23) << h.message << paint("2", "  " + h.actor) << "\n";
    }

    void remove(int id, const std::string& cmd) {
        Entry e = entry(id);
        // Two words for two different things; a slip should not cancel a confirmed visit.
        if (cmd == "decline" && e.status == "confirmed") throw UserError("#" + std::to_string(id) + " is confirmed. To cancel it: cancel " + std::to_string(id));
        if (cmd == "cancel" && e.status == "pending") throw UserError("#" + std::to_string(id) + " is only a request. To decline it: decline " + std::to_string(id));
        removeAppointment(db, id, actor, Scope::AnyEntry);
        done(id);
        tell(id, false);
        if (!e.frequency.empty()) std::cout << "Only this one was " << (cmd == "cancel" ? "cancelled" : "declined") << ". For later ones too: cancel ID following\n";
    }

    void conflicts() {
        auto list = listConflicts(db);
        if (list.items.empty()) std::cout << "No conflicts.\n";
        std::vector<int> ids;
        for (const auto& c : list.items) for (const auto& side : c.sides) ids.push_back(side.id);
        auto found = findEntries(db, ids);
        for (const auto& c : list.items) {
            std::cout << paint("1", formatDateTime(c.start) + " to " +
                                        (localDate(c.start) == localDate(c.end) ? formatTime(c.end) : formatDateTime(c.end)));
            if (c.competingRequests) std::cout << "  " << c.sides.size() << " requests for the same time: confirm one";
            if (c.occurrences > 1) std::cout << "  (first of " << c.occurrences << ")";
            std::cout << "\n";
            for (const auto& side : c.sides) {
                auto e = found.find(side.id);
                if (e != found.end()) line(e->second, formatRange(side.start, side.end), 22);
            }
        }
        if (list.total > static_cast<int>(list.items.size())) std::cout << list.total - list.items.size() << " more not shown.\n";
    }

    static bool isClientNumber(const std::string& s) {
        return s.size() > 1 && s.size() < 11 && (s[0] == 'C' || s[0] == 'c') && s.find_first_not_of("0123456789", 1) == std::string::npos;
    }
    static int clientArg(const std::string& s) {
        if (!isClientNumber(s)) throw UserError("Give the client's number, such as C7. See: clients");
        return number(s.substr(1), "The client's number");
    }

    void client(int id) {
        const auto c = findClient(db, id);
        if (!c) throw UserError("There is no client " + clientNumber(id) + ".");
        std::cout << paint(theme::kHeading, "✦ " + clientNumber(id) + "  " + (c->name.empty() ? "(no name given)" : c->name)) << "\n"
                  << "  " << theme::rule(std::max(1, columns - 4), color) << "\n";
        if (!c->phone.empty()) std::cout << "  " << paint(theme::kMuted, pad("Phone", 11)) << c->phone << "\n";
        if (!c->email.empty()) std::cout << "  " << paint(theme::kMuted, pad("Email", 11)) << c->email << "\n";
        std::cout << "  " << paint(theme::kAccentBold, "Appointments") << "\n";
        for (const auto& e : appointmentsOf(db, id)) {
            mark(e.id);
            std::cout << "  " << pad("#" + std::to_string(e.id), 7) << pad(formatNumericDate(localDate(e.start)) + " " + formatTime(e.start), 21) << statusText(e) << e.title << "\n";
        }
    }

    void followUpFor(int clientId, const Args& when) {
        const auto c = findClient(db, clientId);
        if (!c) throw UserError("There is no client " + clientNumber(clientId) + ".");
        Instant from = c->last ? c->last : c->next;
        if (!from) from = entry(c->latest).start;
        const Instant start = whenFrom(from, when);
        Booked b = bookForClient(db, clientId, start, "", actor);
        log("booked this appointment for " + clientNumber(clientId), b.id, formatDateTime(start));
        done(b.id);
        tell(b.id, b.emailed);
    }

    /// The explanations begin in column 32, or further to the right on a wider screen.
    void help(const std::string& text) const {
        std::istringstream in(text);
        for (std::string l; std::getline(in, l);) {
            const bool two = l.size() > 32 && l[31] == ' ' && l[32] != ' ';
            std::cout << (two ? pad(l.substr(0, 32), 32) + l.substr(32) : l) << "\n";
        }
    }

    void clients(const Args& a) {
        std::string search;
        for (size_t i = 1; i < a.size(); ++i) search += (i > 1 ? " " : "") + a[i];
        auto all = findClients(db, search);
        if (all.empty()) std::cout << (search.empty() ? "No clients yet.\n" : "No client matches \"" + search + "\".\n");
        for (const auto& c : all) {
            mark(c.id);
            std::cout << "  " << pad(clientNumber(c.id), 6) << pad(c.name.empty() ? "(no name)" : c.name, 19) << pad(c.phone, 14) << pad(c.email, 23);
            if (c.next) std::cout << "next " << formatNumericDate(localDate(c.next));
            else if (c.last) std::cout << "last " << formatNumericDate(localDate(c.last));
            std::cout << "\n";
        }
    }

    void openList(const Args& a) {
        const Date first = a.size() > 1 ? date(a[1]) : localDate(nowInstant());
        const int days = a.size() > 2 ? number(a[2], "The number of days", 1, 366) : 14;
        const auto open = loadAvailability(db, staffSettings(), first, days);
        for (int i = 0; i < days; ++i) {
            std::cout << "  " << pad(formatDate(addDays(first, i)), 13);
            for (Instant t : open[i]) std::cout << formatTime(t) << "  ";
            std::cout << (open[i].empty() ? paint("2", "nothing open") : "") << "\n";
        }
    }

    /// Booking rules without the limits that are meant for clients.
    Settings staffSettings() {
        Settings s = loadSettings(db);
        s.minNoticeMinutes = 0;
        s.horizonDays = 100000;
        return s;
    }

    void activity(const Args& a) {
        if (!administrator()) throw UserError("Only administrators can see the record of activity.");
        int days = 7, id = 0;
        std::string who;
        for (size_t i = 1; i < a.size(); ++i) {
            if (a[i][0] == '#') id = number(a[i], "The ID");
            else if (i == 1 && a[i].find_first_not_of("0123456789") == std::string::npos) days = number(a[i], "The number of days", 1, 10000);
            else who = a[i];
        }
        auto list = readActivity(db, days, who, id);
        if (list.empty()) std::cout << "Nothing was recorded.\n";
        for (const auto& x : list) {
            if (x.entryId) mark(x.entryId);
            std::cout << "  " << formatNumericDate(localDate(x.at)) << " " << pad(formatTime(x.at), 9) << pad(x.account, 14) << pad(x.application, 9) << x.action
                      << (x.entryId ? " #" + std::to_string(x.entryId) : "") << (x.detail.empty() ? "" : paint("2", "  " + x.detail)) << "\n";
        }
        if (list.size() == 5000) std::cout << "Only the latest 5000 are shown. Give fewer days, an account or an appointment.\n";
    }

    void exportFile(const Args& a) {
        int days = a.size() > 2 ? number(a[2], "The number of days", 1, 400) : 90;
        Date today = localDate(nowInstant());
        auto list = mergedSchedule(db, localInstant(today, 0), localInstant(addDays(today, days), 0));
        // Holds client details, so only this user may read it; never overwrites a file.
        platform::writePrivateFile(a[1], exportIcs(list), false);
        std::cout << "Saved " << list.size() << " entries to " << a[1] << "\n";
    }

    static std::string purpose(const std::string& text) {
        std::string p = lower(text);
        if (p != "busy" && p != "requests") throw UserError("End with \"busy\" (times you are not available) or \"requests\" (clients asking for appointments).");
        return p;
    }

    static std::string sourceName(const std::string& text) {
        std::string name = oneLine(text, 100);
        if (name.empty()) throw UserError("Give the source a name.");
        return name;
    }

    void sources() {
        Result r = db.query("SELECT id, name, purpose, url, enabled, sync_requested, last_error, last_warning, "
                            "extract(epoch FROM last_success_at)::bigint AS ok FROM calendar_sources WHERE administrator_id = $1 ORDER BY name", {db.administrator});
        if (r.rows() == 0) std::cout << "No calendars yet. Use add or import.\n";
        for (int i = 0; i < r.rows(); ++i) {
            mark(r.integer(i, "id"));
            std::cout << "  " << pad("#" + r.text(i, "id"), 6) << pad(r.text(i, "name"), 26) << pad(r.text(i, "purpose"), 10);
            if (!r.boolean(i, "enabled")) std::cout << paint(theme::kMuted, "◌ paused");
            else if (!r.isNull(i, "last_error")) std::cout << paint(theme::kDangerBadge, " ▲ FAILED ");
            else if (r.isNull(i, "ok")) std::cout << paint(theme::kWarning, "◆ waiting for first check");
            else std::cout << paint(theme::kSuccess, "● ok");
            if (!r.isNull(i, "ok")) std::cout << "  last read " << formatDateTime(r.integer(i, "ok"));
            if (r.boolean(i, "sync_requested") && r.boolean(i, "enabled") && !r.isNull(i, "ok")) std::cout << "  (check requested)";
            std::cout << "\n        " << paint("2", r.isNull(i, "url") ? "imported file" : r.text(i, "url")) << "\n";
            for (const char* col : {"last_error", "last_warning"}) {
                std::istringstream lines(r.text(i, col));
                for (std::string l; std::getline(lines, l);) std::cout << "        " << paint("33", l) << "\n";
            }
        }
    }

    void addSource(const Args& a) {
        std::string name = sourceName(a[1]), url = trim(a[2]), use = purpose(a[3]);
        if (lower(url.substr(0, 9)) == "webcal://") url = "https://" + url.substr(9);
        std::string start = lower(url.substr(0, 8));
        if ((start != "https://" && start.substr(0, 7) != "http://") || url.size() > 2000 || oneLine(url, 2000) != url) {
            throw UserError("The address must start with https://, http:// or webcal://.");
        }
        Result r = db.query("INSERT INTO calendar_sources (name, purpose, url, administrator_id) VALUES ($1, $2, $3, $4) ON CONFLICT (administrator_id, name) DO NOTHING",
                            {name, use, url, db.administrator});
        if (r.affected() == 0) throw UserError("There is already a source named \"" + name + "\".");
        std::cout << "Added. The server will check it within a few seconds. See: sources\n";
    }

    void importFile(const Args& a) {
        std::string name = sourceName(a[1]), use = purpose(a[3]);
        std::error_code error;
        const auto file = platform::toPath(a[2]);
        const bool regular = std::filesystem::is_regular_file(file, error);
        const auto size = regular ? std::filesystem::file_size(file, error) : 0;
        if (!regular || error) throw UserError("Cannot find the file " + a[2] + ".");
        if (size > 10 * 1024 * 1024) throw UserError("The file is larger than 10 MB.");
        std::ifstream in(file, std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (in.bad() || content.size() != size) throw UserError("Cannot read " + a[2] + ".");
        parseCalendar(content, nowInstant(), nowInstant() + 86400, 30);  // refuse unreadable files before replacing anything

        Result r = db.query(R"(
            INSERT INTO calendar_sources (name, purpose, content, administrator_id) VALUES ($1, $2, $3::bytea, $4)
            ON CONFLICT (administrator_id, name) DO UPDATE SET content = excluded.content, enabled = true
                WHERE calendar_sources.url IS NULL AND calendar_sources.purpose = excluded.purpose
            RETURNING id)", {name, use, toHex(content), db.administrator});
        if (r.rows() == 0) throw UserError("\"" + name + "\" is already used by a different kind of source.");
        int id = r.integer(0, "id");
        const std::string problem = syncSource(db, id, nullptr);
        if (!problem.empty()) throw UserError("The file was saved but could not be merged: " + problem);
        Result n = db.query("SELECT count(*) AS n, (SELECT last_warning FROM calendar_sources WHERE id = $1) AS w "
                            "FROM schedule_entries WHERE source_id = $1 AND ends_at > now()", {id});
        std::cout << "Merged. \"" << name << "\" has " << n.text(0, "n") << (n.text(0, "n") == "1" ? " upcoming entry.\n" : " upcoming entries.\n");
        if (!n.isNull(0, "w")) std::cout << paint("33", n.text(0, "w")) << "\n";
        summary();
    }

    void enable(int id, bool on) {
        Result r = db.query("UPDATE calendar_sources SET enabled = $2, sync_requested = $2 WHERE id = $1 AND administrator_id = $3 RETURNING name", {id, on, db.administrator});
        if (r.rows() == 0) throw UserError("There is no source #" + std::to_string(id) + ".");
        std::cout << r.text(0, "name") << (on ? " will be checked again.\n" : " is paused. The times already read from it still count.\n");
    }

    void removeSource(int id) {
        Result r = db.query("SELECT name FROM calendar_sources WHERE id = $1 AND administrator_id = $2", {id, db.administrator});
        if (r.rows() == 0) throw UserError("There is no source #" + std::to_string(id) + ".");
        if (interactive) {
            std::cout << "Remove \"" << r.text(0, "name") << "\" and its busy times? Type yes: " << std::flush;
            std::string answer;
            platform::readLine(answer);
            if (lower(trim(answer)) != "yes") { std::cout << "Nothing was removed.\n"; return; }
        }
        Database::Transaction tx(db);
        lockSchedule(tx);
        tx.query("DELETE FROM schedule_entries WHERE source_id = $1 AND kind = 'busy'", {id});
        tx.query("DELETE FROM calendar_sources WHERE id = $1", {id});
        tx.commit();
        std::cout << "Removed.\n";
    }

    void hours(const Args& a) {
        if (a.size() == 2) throw UserError("Say which hours, e.g. hours sat 10-2, hours mon 9-12 1-5, or hours sat closed.");
        if (a.size() > 2) {
            std::string text;
            for (size_t i = 2; i < a.size(); ++i) text += (i > 2 ? " " : "") + a[i];
            int day = -1;
            for (int d = 0; d < 7; ++d) if (a[1].size() >= 3 && lower(kDays[d]).compare(0, a[1].size(), lower(a[1])) == 0) day = d;
            if (day >= 0) {
                setWeekdayHours(db, day, parseHours(text));
            } else {
                const size_t dots = a[1].find("..");
                Date first, last;
                try {
                    first = date(a[1].substr(0, dots));
                    last = dots == std::string::npos ? first : date(a[1].substr(dots + 2));
                } catch (const UserError&) {
                    throw UserError("Give a weekday (mon to sun), a date such as 2026-12-24, or two dates such as 2026-12-24..2027-01-01.");
                }
                if (lower(text) == "usual") removeSpecialHours(db, first, last);
                else setSpecialHours(db, first, last, parseHours(text));
            }
        }
        const Settings s = loadSettings(db);
        for (int d = 0; d < 7; ++d) {
            auto h = s.hours.find(d);
            std::cout << "  " << pad(kDays[d], 11) << (h == s.hours.end() ? "closed" : hoursText(h->second)) << "\n";
        }
        bool any = false;
        for (const auto& x : s.special) {
            if (x.first < localDate(nowInstant())) continue;
            if (!any) std::cout << "Days that are different\n";
            any = true;
            std::cout << "  " << pad(formatDateYear(x.first), 19) << hoursText(x.second) << "\n";
        }
        if (a.size() > 2) {
            const auto outside = appointmentsOutsideHours(db);
            if (!outside.empty()) std::cout << paint("33", "Confirmed appointments outside these hours, which stay as they are:") << "\n";
            for (size_t i = 0; i < outside.size() && i < 20; ++i) line(outside[i], formatDateTime(outside[i].start), 23);
            if (outside.size() > 20) std::cout << "  and " << outside.size() - 20 << " more\n";
        }
    }

    void rules(const Args& a) {
        if (a.size() == 2) throw UserError("Give a number as well, e.g. rules length 45.");
        if (a.size() == 3) {
            std::string rule = lower(a[1]);
            if (rule == "length") db.query("UPDATE administrators SET appointment_minutes = $1 WHERE id = $2", {number(a[2], "The length", 5, 480), db.administrator});
            else if (rule == "notice") db.query("UPDATE administrators SET min_notice_minutes = $1 WHERE id = $2", {number(a[2], "The notice", 0, 43200), db.administrator});
            else if (rule == "horizon") db.query("UPDATE administrators SET horizon_days = $1 WHERE id = $2", {number(a[2], "The horizon", 1, 365), db.administrator});
            else throw UserError("The rules are length, notice and horizon.");
        }
        Settings s = loadSettings(db);
        std::cout << "  length     " << s.appointmentMinutes << " minutes per appointment\n"
                  << "  notice     " << s.minNoticeMinutes << " minutes at least before an appointment\n"
                  << "  horizon    " << s.horizonDays << " days bookable ahead\n"
                  << "  time zone  " << s.timeZone << " (set on the server)\n";
    }
};

Args split(const std::string& line) {
    Args out;
    std::string word;
    bool inWord = false;
    char quote = 0;
    for (char c : line) {
        if (quote) {
            if (c == quote) quote = 0; else word += c;
        } else if (c == '"' || c == '\'') {
            quote = c;
            inWord = true;
        } else if (c == ' ' || c == '\t') {
            if (inWord) out.push_back(word);
            word.clear();
            inWord = false;
        } else {
            word += c;
            inWord = true;
        }
    }
    if (quote) throw UserError("A quotation mark is not closed.");
    if (inWord) out.push_back(word);
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    platform::prepareConsole();
    Args args(argv + 1, argv + argc);
    if (!args.empty() && (args[0] == "help" || args[0] == "--help" || args[0] == "-h")) {
        std::cout << "Usage: QuantaSereneStaff [[--for NAME] COMMAND]   (without a command: the menu)\n"
                     "       QuantaSereneStaff --demo                 (a tutorial, which needs no database)\n"
                     "Set DATABASE_URL, or database_url in quantaserene.conf, to the address of the scheduling database.\n\n" << kHelp;
        return 0;
    }
    // Memory may hold notes; a crash must not write it to disk.
    platform::forbidCoreDumps();
    // Some editors and web pages turn the two hyphens into a dash.
    if (args.size() == 1 && (args[0] == "--demo" || args[0] == "–demo" || args[0] == "—demo")) return runDemo();
    try {
        loadConfig();
    } catch (const std::exception& e) {
        std::cerr << e.what() << std::endl;
        return 2;
    }
    const std::string url = configuredDatabaseUrl();
    if (url.empty()) {
        std::cerr << "Set DATABASE_URL or database_url in quantaserene.conf first (or see the tutorial: QuantaSereneStaff --demo), e.g. postgresql://maria@db.example.com/quantaserene\n";
        return 2;
    }
    try {
        Database db(url);
        setBusinessTimeZone(loadSettings(db).timeZone);
        App app(db, args.empty());
        if (args.size() > 2 && args[0] == "--for") {
            app.workOn(args[1]);
            args.erase(args.begin(), args.begin() + 2);
        }
        if (!args.empty()) {
            app.run(args);
            return 0;
        }
        app.log("signed in");
        if (app.hasScreen()) {
            app.menu();
        } else {
            const bool color = platform::outputIsTerminal() && !std::getenv("NO_COLOR");
            std::cout << theme::pageTitle("QuantaSerene", color) << theme::paint(color, theme::kMuted, "  ·  signed in as ")
                      << theme::paint(color, theme::kSubheading, app.user()) << ". Type help for commands.\n";
            app.summary();
        }
        const bool colorPrompt = platform::outputIsTerminal() && !std::getenv("NO_COLOR");
        const std::string prompt = colorPrompt ? theme::paint(true, theme::kAccentBold, "quanta") + theme::paint(true, theme::kMuted, " › ") : "> ";
        std::string line;
        while (!app.wantsToQuit() && std::cout << prompt << std::flush && platform::readLine(line)) {
            try {
                Args words = split(line);
                if (words.empty()) continue;
                if (words[0] == "quit" || words[0] == "exit") break;
                app.run(words);
            } catch (const std::exception& e) {
                std::cout << e.what() << std::endl;
            }
        }
        app.log("signed out");
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }
}
