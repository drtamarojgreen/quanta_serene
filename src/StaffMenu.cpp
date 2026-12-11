#include "StaffMenu.h"
#include "Config.h"

#include <algorithm>
#include <iostream>
#include <sstream>

#include "AppointmentBook.h"
#include "Availability.h"
#include "OfficeHours.h"
#include "TerminalTheme.h"
#include "TextEditor.h"

StaffMenu::Exit StaffMenu::open() {
    places = {{Kind::Menu}};
    return loop();
}

StaffMenu::Exit StaffMenu::openCalendar(std::string& v, Date& d) {
    view = v;
    shown = d;
    places = {{Kind::Calendar}};
    Exit e = loop();
    v = view;
    d = shown;
    return e;
}

StaffMenu::Exit StaffMenu::openNotes(int id) {
    places = {{Kind::Menu}};
    go(Kind::Notes, id);
    return loop();
}

StaffMenu::Exit StaffMenu::writeNote(int id, NoteSection section) {
    places = {{Kind::Menu}};
    go(Kind::Notes, id);
    writeFirst = section;
    return loop();
}

// ------------------------------------------------------------------ moving about

void StaffMenu::go(Kind kind, int id) {
    Place p{kind};
    p.id = id;
    places.push_back(p);
}

/// From the bar at the top: back leads to the main menu, not through everything seen before.
void StaffMenu::start(Kind kind) {
    places = {{Kind::Menu}};
    if (kind != Kind::Menu) go(kind);
}

void StaffMenu::back() {
    places.pop_back();
    if (!places.empty()) return;
    finished = true;
    exit = Exit::Commands;
}

void StaffMenu::turn(int pages) {
    Date to = view == "day" ? addDays(shown, pages) : view == "week" ? addDays(shown, 7 * pages) : addMonths(shown, pages);
    if (to.year < 1971 || to.year > 2199) throw UserError("The calendar ends there.");
    shown = to;
    places.back().focus = -1;
    places.back().scroll = 0;
}

bool StaffMenu::perform(const std::function<void()>& what, bool wait) {
    screen->pause();
    std::cout << theme::bar(" ✦ QuantaSerene" + (whose().empty() ? "" : "  ·  " + whose()), screen->width(), color, theme::kTopBar) << "\n"
              << theme::rule(screen->width(), color) << "\n\n";
    bool ok = true;
    try {
        what();
    } catch (const std::exception& e) {
        std::cout << e.what() << "\n";
        wait = true;
        ok = false;
    }
    if (wait) tools.ask("\nPress Enter to go on.");
    screen->resume();
    counted = 0;
    places.back().focus = -1;  // what was chosen may now stand for something else
    active = nowInstant();
    return ok;
}

void StaffMenu::runWith(const Args& command) {
    perform([=] { tools.run(command); });
}

StaffMenu::Args StaffMenu::askWhen(const std::string& question) {
    std::istringstream words(tools.ask(question + " (e.g. 2027-01-31 14:30 or tomorrow 9:00; Enter for no change):"));
    Args out;
    for (std::string w; words >> w;) out.push_back(w);
    if (!out.empty() && out.size() != 2) throw UserError("Give a date and a time.");
    return out;
}

bool StaffMenu::sure(const std::string& question) {
    std::string answer = tools.ask(question + " Type yes:");
    if (answer == "yes" || answer == "Yes" || answer == "y") return true;
    std::cout << "Nothing was changed.\n";
    return false;
}

// ------------------------------------------------------------------------- pages

void StaffMenu::count() {
    if (nowInstant() - counted < 10) return;
    requests = static_cast<int>(pendingRequests(db).size());
    conflicts = listConflicts(db, 1).total;
    over = static_cast<int>(appointmentsToComplete(db).size());
    schedules = tools.schedules();
    session = tools.hasNotes() ? tools.currentSession() : 0;
    counted = nowInstant();
}

// --------------------------------------------------------------- drop-down menus

std::vector<StaffMenu::Menu> StaffMenu::makeMenus(const View& p) {
    auto press = [this](int k) { return [this, k] { key(k, View()); }; };
    auto look = [this](const std::string& v) {
        return [this, v] {
            if (places.back().kind != Kind::Calendar) {  // from elsewhere: the current day, week or month
                start(Kind::Calendar);
                shown = localDate(nowInstant());
            }
            view = v;
            places.back().focus = -1;
            places.back().scroll = 0;
        };
    };
    auto number = [](int n) { return n ? std::to_string(n) : std::string(); };
    auto titled = [](const std::string& title, int n) { return n ? title + " (" + std::to_string(n) + ")" : title; };
    std::vector<Menu> all;
    all.push_back({"Menu", 'e', {{"Main menu", "0", press('0')},
                                 {"Type commands", "", [this] { finished = true; exit = Exit::Commands; }},
                                 {full ? "80 columns" : "Full screen", "f", press('f')},
                                 {"Help", "", [this] { go(Kind::Help); }},
                                 {"Quit", "", [this] { finished = true; exit = Exit::Quit; }}}});
    all.push_back({"Calendar", 'c', {{"Day", "", look("day")}, {"Week", "", look("week")}, {"Month", "", look("month")},
                                     {"Today", "", [this, look] { look(view)(); shown = localDate(nowInstant()); }},
                                     {"Go to date...", "", [this, look] { look(view)(); key('g', View()); }},
                                     {"Open times", "", [this] { start(Kind::Open); }}, {"Office hours", "", [this] { start(Kind::Hours); }}}});
    all.push_back({titled("Appointments", requests + conflicts + over), 'a',
                   {{"New appointment...", "6", press('6')}, {"Requests", number(requests), press('2')}, {"Conflicts", number(conflicts), press('3')},
                    {"To finish", number(over), press('4')}, {"Recurring", "", press('5')},
                    {"Clients", "", [this] { search.clear(); start(Kind::Clients); }}}});
    if (session) {
        all.back().items.insert(all.back().items.begin(), {"Notes for this session", "n", [this] { openSession(); }});
    }
    const View everything = toolsPage();
    all.push_back({"Tools", 'o', everything.actions});
    if (schedules.size() > 1) {  // staff work for everyone; an administrator has one
        Menu whose{"Schedule", 's', {}};
        for (const auto& x : schedules) {
            const int id = x.id;
            whose.items.push_back({(id == db.administrator ? "* " : "  ") + x.name, number(x.waiting), [this, id] {
                tools.workOn(id);
                counted = 0;
                recorded.clear();
                search.clear();
                // A page about one appointment or calendar belongs to the schedule left behind.
                const Kind k = places.back().kind;
                if (k == Kind::Entry || k == Kind::Client || k == Kind::Dates || k == Kind::Source) start(Kind::Menu);
                else places.back() = Place{k};
            }});
        }
        all.push_back(whose);
    }
    if (!p.actions.empty() && places.back().kind != Kind::Tools) all.push_back({"Actions", 'i', p.actions});
    return all;
}

// Titles are drawn as " Title ▾ " one after another.
int StaffMenu::menuColumn(int menu) const {
    int column = 0;
    for (int i = 0; i < menu; ++i) column += displayWidth(menus[i].title) + 4;
    return column;
}

int StaffMenu::menuAt(int column) const {
    for (size_t i = 0; i < menus.size(); ++i) {
        const int from = menuColumn(static_cast<int>(i));
        if (column >= from && column < from + displayWidth(menus[i].title) + 4) return static_cast<int>(i);
    }
    return -1;
}

/// Width of the open menu, borders included.
int StaffMenu::menuWidth(int menu) const {
    int width = 0;
    for (const auto& i : menus[menu].items) width = std::max(width, displayWidth(i.label) + (i.hint.empty() ? 0 : displayWidth(i.hint) + 2));
    return std::min(width + 4, screen->width());
}

static int leftOf(int column, int width, int screenWidth) { return std::max(0, std::min(column, screenWidth - width)); }

int StaffMenu::itemAt(int row, int column) const {
    if (open_ < 0) return -1;
    const int width = menuWidth(open_), left = leftOf(menuColumn(open_), width, screen->width());
    const int item = row - 2;  // below the bar and the border
    if (column < left || column >= left + width || item < 0 || item >= static_cast<int>(menus[open_].items.size())) return -1;
    return item;
}

std::vector<TerminalScreen::Overlay> StaffMenu::drawnMenu() const {
    std::vector<TerminalScreen::Overlay> out;
    if (open_ < 0) return out;
    const Menu& m = menus[open_];
    const int width = menuWidth(open_), left = leftOf(menuColumn(open_), width, screen->width());
    std::string edge;
    for (int i = 0; i < width - 2; ++i) edge += "─";
    const std::string vbar = theme::paint(color, theme::kBorder, "│");
    out.push_back({0, menuColumn(open_), theme::paint(color, theme::kTopBarActive, " " + m.title + " ▾ ")});
    out.push_back({1, left, theme::paint(color, theme::kBorder, "╭" + edge + "╮")});
    for (size_t i = 0; i < m.items.size(); ++i) {
        const std::string& hint = m.items[i].hint;
        const std::string label = fit(m.items[i].label, width - 4 - displayWidth(hint));
        const bool here = static_cast<int>(i) == chosen;
        const std::string inside = here
            ? std::string(theme::focusPrefix(color)) + " " + label + hint + " \033[0m"
            : " " + label + theme::paint(color, theme::kMuted, hint) + " ";
        out.push_back({static_cast<int>(i) + 2, left, vbar + inside + vbar});
    }
    out.push_back({static_cast<int>(m.items.size()) + 2, left, theme::paint(color, theme::kBorder, "╰" + edge + "╯")});
    return out;
}

void StaffMenu::openMenu(int menu, int item) {
    if (open_ < 0) screen->followMouse(true);
    open_ = menu;
    chosen = item;
}

void StaffMenu::closeMenu() {
    if (open_ >= 0) screen->followMouse(false);
    open_ = chosen = -1;
    justOpened = false;
}

void StaffMenu::choose(const Item& item) {
    auto act = item.go;
    closeMenu();
    act();
}

bool StaffMenu::menuKey(int k) {
    const int count = static_cast<int>(menus.size());
    if (open_ < 0) {
        if (k == kF10) { openMenu(0, 0); return true; }
        for (int i = 0; i < count; ++i) if (k == menus[i].key) { openMenu(i, 0); return true; }
        return false;
    }
    const int items = static_cast<int>(menus[open_].items.size());
    if (k == kLeft) openMenu((open_ + count - 1) % count, 0);
    else if (k == kRight) openMenu((open_ + 1) % count, 0);
    else if (k == kDown || k == kTab) chosen = (chosen + 1) % items;
    else if (k == kUp || k == kBackTab) chosen = (std::max(chosen, 0) + items - 1) % items;
    else if (k == kEnter && chosen >= 0) choose(Item(menus[open_].items[chosen]));
    else if (k == kEnter || k == kEscape || k == kF10 || k == 'q') closeMenu();
    else if (k == 3 || k == 4) { closeMenu(); return false; }
    else for (int i = 0; i < count; ++i) if (k == menus[i].key) { if (i == open_) closeMenu(); else openMenu(i, 0); break; }
    return true;
}

/// Adds lines of text, wrapped to the screen. Lines about an ID can be opened.
void StaffMenu::addText(View& p, const Captured& c, Kind opens) {
    std::istringstream in(c.text);
    int number = 0;
    for (std::string l; std::getline(in, l); ++number) {
        const int first = static_cast<int>(p.lines.size());
        for (const auto& piece : wrapIndented(l, screen->width())) p.lines.push_back(piece);
        for (const auto& row : c.rows) {
            if (row.first != number) continue;
            const int id = row.second;
            for (int i = first; i < static_cast<int>(p.lines.size()); ++i) {
                p.spots.push_back({i, 0, screen->width(), [this, opens, id] { go(opens, id); }, i == first});
            }
        }
    }
}

void StaffMenu::spread(View& p) const {
    const int room = screen->rows() - 2, lines = static_cast<int>(p.lines.size());
    const int each = full && lines ? std::min(3, room / lines) : 1;
    if (each < 2) return;
    std::vector<std::string> out;
    for (const auto& l : p.lines) {
        out.push_back(l);
        out.insert(out.end(), each - 1, "");
    }
    p.lines = out;
    for (auto& s : p.spots) s.line *= each;
}

void StaffMenu::addChoice(View& p, const std::string& label, std::function<void()> go) {
    const std::string inner = full ? fit(label, std::max(1, screen->width() - 8)) : label;
    const std::string plain = "  [ ▸ " + inner + " ]";
    const std::string styled = "  " + theme::paint(color, theme::kAccent, "[ ▸ ") + theme::paint(color, theme::kSubheading, inner) +
                               theme::paint(color, theme::kAccent, " ]");
    if (p.firstChoice < 0) p.firstChoice = static_cast<int>(p.spots.size());
    p.spots.push_back({static_cast<int>(p.lines.size()), 2, displayWidth(plain) - 2, go});
    p.lines.push_back(styled);
    p.actions.push_back({label, "", go});
}

StaffMenu::View StaffMenu::page() {
    View p = plainPage();
    switch (places.back().kind) {
        case Kind::Calendar: case Kind::Notes: case Kind::Hours: case Kind::Help: break;  // fill the window themselves, or are for reading
        default: spread(p);
    }
    return p;
}

StaffMenu::View StaffMenu::plainPage() {
    Place& here = places.back();
    switch (here.kind) {
        case Kind::Menu: return menuPage();
        case Kind::Help: return listPage("Help", {"help"}, "");
        case Kind::Calendar: return calendarPage();
        case Kind::Requests: return listPage("Requests waiting for an answer", {"pending"}, "Open a request to confirm, move or decline it.");
        case Kind::Conflicts: return listPage("Conflicts to resolve", {"conflicts"}, "Open either side to move it or to keep both.");
        case Kind::Finish: return listPage("Over, but not marked as completed", {"complete"}, "Open one to complete it, add notes and book a follow-up.");
        case Kind::Series: return listPage("Recurring appointments", {"series"}, "Open one to move, extend or cancel it.");
        case Kind::Dates: return listPage("All dates", {"series", std::to_string(here.id)}, "");
        case Kind::Tools: return toolsPage();
        case Kind::Sources: return listPage("Calendars and booking sites", {"sources"}, "Open one to pause or remove it.", Kind::Source);
        case Kind::Source: return sourcePage(here.id);
        case Kind::Entry: return entryPage(here.id);
        case Kind::Notes: return notesPage(here);
        case Kind::Clients: {
            View p = listPage(search.empty() ? "Clients" : "Clients with \"" + search + "\"", search.empty() ? Args{"clients"} : Args{"clients", search},
                              "Open a client to see all their appointments, or to book a follow-up.", Kind::Client);
            p.footer.insert(p.footer.begin(), {"/ search", '/'});
            return p;
        }
        case Kind::Client: return clientPage(here.id);
        case Kind::Open: return openPage();
        case Kind::OpenTime: return openTimePage(here);
        case Kind::Hours: return hoursPage();
        case Kind::Activity: return listPage("What staff and administrators did in the last 7 days", {"activity"}, "For more: Type commands, and activity DAYS.");
        case Kind::AccessLog: {
            View p;
            p.lines = {theme::pageTitle("Who used the notes", color), theme::rule(screen->width(), color)};
            addText(p, {tools.accessLog(), {}}, Kind::Entry);
            p.footer = {{"PgUp PgDn", 0}, {"F10 menus", kF10}, {"q back", 'q'}};
            return p;
        }
    }
    return View();
}

StaffMenu::View StaffMenu::menuPage() {
    View p;
    const int w = screen->width();
    std::string header = "  " + theme::pageTitle("QuantaSerene", color) + theme::paint(color, theme::kMuted, "  ·  signed in as ") +
                         theme::paint(color, theme::kSubheading, user);
    if (!whose().empty()) header += theme::paint(color, theme::kMuted, "  ·  schedule of ") + theme::paint(color, theme::kAccent, whose());
    p.lines.push_back(header);
    p.lines.push_back("  " + theme::rule(std::max(1, w - 4), color));

    // At-a-glance status strip.
    std::string strip = "  ";
    if (requests == 0 && conflicts == 0 && over == 0) {
        strip += theme::paint(color, theme::kSuccess, "✓ All clear — no requests, conflicts, or unfinished appointments waiting");
    } else {
        auto pill = [&](const std::string& text, const char* code) {
            if (strip.size() > 2) strip += "   ";
            strip += theme::paint(color, code, text);
        };
        if (requests > 0) pill("◆ " + std::to_string(requests) + (requests == 1 ? " request waiting" : " requests waiting"), theme::kWarningBold);
        if (conflicts > 0) pill("▲ " + std::to_string(conflicts) + (conflicts == 1 ? " conflict" : " conflicts"), theme::kDanger);
        if (over > 0) pill("○ " + std::to_string(over) + " to finish", theme::kAccentBold);
    }
    p.lines.push_back(strip);
    p.lines.push_back("  " + theme::rule(std::max(1, w - 4), color));

    auto item = [&](const std::string& name, const std::string& about, int k, const char* aboutColor = theme::kMuted) {
        const std::string badge = theme::keycap(std::string(1, static_cast<char>(k)), color);
        const std::string label = theme::paint(color, theme::kSubheading, fit(name, 19 * w / 80));
        const std::string text = "  " + badge + "  " + label + theme::paint(color, aboutColor, about);
        p.spots.push_back({static_cast<int>(p.lines.size()), 0, w, [this, k] { key(k, View()); }});
        p.lines.push_back(text);
    };
    auto some = [](int n, const std::string& one, const std::string& more, const std::string& none) {
        return n == 0 ? none : std::to_string(n) + (n == 1 ? one : more);
    };
    if (session) item("This session", "earlier notes, and writing new ones", 'n', theme::kSuccess);
    item("Calendar", "day, week and month", '1');
    item("Requests", some(requests, " client is waiting", " clients are waiting", "nobody is waiting"), '2', requests ? theme::kWarning : theme::kMuted);
    item("Conflicts", some(conflicts, " to resolve", " to resolve", "none"), '3', conflicts ? theme::kDanger : theme::kMuted);
    item("Finish", some(over, " appointment is over", " appointments are over", "complete appointments, book follow-ups"), '4', over ? theme::kAccent : theme::kMuted);
    item("Series", "recurring appointments", '5');
    item("New appointment", "book one yourself", '6');
    item("Tools", "import, export, calendars, office hours", '7');
    item("Commands", "type commands instead", '8');
    item("Quit", "", '9');
    p.lines.push_back("");
    Captured unsent = tools.capture({"unsent"});
    addText(p, unsent, Kind::Entry);
    p.footer = {{"↑ ↓ choose", 0}, {"Enter open", kEnter}, {"F10 menus", kF10}, {"or click", 0}};
    return p;
}

StaffMenu::View StaffMenu::calendarPage() {
    ViewStyle style;
    style.color = color;
    style.now = nowInstant();
    style.today = localDate(style.now);
    style.dayStart = config().dayStart;
    style.dayEnd = config().dayEnd;
    style.width = std::max(70, screen->width());
    style.height = screen->rows() - 2;
    style.stretch = full;
    const Date first = view == "day" ? shown : view == "week" ? weekStart(shown) : weekStart(monthStart(shown));
    const Date end = view == "day" ? addDays(shown, 1) : view == "week" ? addDays(first, 7) : monthGridEnd(shown);
    const auto entries = mergedSchedule(db, localInstant(first, 0), localInstant(end, 0));
    const Settings s = loadSettings(db);
    HotSpots hot;
    std::istringstream text(view == "day" ? dayView(shown, entries, s, style, &hot)
                                          : view == "week" ? weekView(shown, entries, s, style, &hot) : monthView(shown, entries, s, style, &hot));
    View p;
    p.arrowsTurnPages = true;
    for (std::string l; std::getline(text, l);) p.lines.push_back(l);
    for (const auto& h : hot) {
        Spot spot{h.line, h.column, h.width, nullptr, h.first};
        if (h.entry) {
            spot.go = [this, h] { go(Kind::Entry, h.entry); };
        } else if (h.open && h.openEnd) {  // a stretch of the month: its details
            spot.go = [this, h] {
                go(Kind::OpenTime);
                places.back().from = h.open;
                places.back().to = h.openEnd;
            };
        } else if (h.day) {
            spot.go = [this, h] {
                shown = *h.day;
                view = "day";
                places.back().focus = -1;
            };
        } else {
            spot.go = [this, h] { runWith({"new", isoDate(localDate(h.open)), clockValue(minuteOfDay(h.open))}); };
        }
        p.spots.push_back(spot);
    }
    p.footer = {{"←", kLeft}, {"→", kRight}, {"d day", 'd'}, {"w week", 'w'}, {"m month", 'm'}, {"t today", 't'}, {"g date", 'g'},
                {"h hours", 'h'}, {"Tab", kTab}, {"F10 menus", kF10}, {"q back", 'q'}};
    return p;
}

StaffMenu::View StaffMenu::listPage(const std::string& title, const Args& command, const std::string& hint, Kind opens) {
    View p;
    p.lines = {theme::pageTitle(title, color), theme::rule(screen->width(), color)};
    Captured c = tools.capture(command);
    addText(p, c, opens);
    if (!hint.empty() && !c.rows.empty()) {
        p.lines.push_back("");
        p.lines.push_back(theme::paint(color, theme::kMuted, "  " + hint));
    }
    p.footer = {{"↑ ↓ choose", 0}, {"Enter open", kEnter}, {"F10 menus", kF10}, {"q back", 'q'}};
    return p;
}

StaffMenu::View StaffMenu::entryPage(int id) {
    View p;
    const std::string n = std::to_string(id);
    auto found = findEntry(db, id);
    p.footer = {{"↑ ↓ choose", 0}, {"Enter do it", kEnter}, {"F10 menus", kF10}, {"q back", 'q'}};
    if (!found) {
        p.lines = {"#" + n + " does not exist any more."};
        return p;
    }
    const Entry e = *found;
    addText(p, tools.capture({"show", n}), Kind::Entry);
    p.lines.push_back("");

    const bool pending = e.status == "pending", confirmed = e.status == "confirmed", completed = e.status == "completed";
    const bool started = e.start <= nowInstant(), repeats = !e.frequency.empty();
    auto choice = [&](const std::string& label, std::function<void()> go) { addChoice(p, label, go); };

    if (e.appointment && pending) {
        choice("Confirm for " + formatDateTime(e.start), [=] { runWith({"confirm", n}); });
        auto all = alternateTimes(db, {id});
        const auto& alternates = all[id];
        for (size_t i = 0; i < alternates.size(); ++i) {
            if (alternates[i].open) choice("Confirm for " + formatDateTime(alternates[i].start), [=] { runWith({"confirm", n, std::to_string(i + 1)}); });
        }
        choice("Confirm for another time...", [=] {
            perform([=] {
                Args when = askWhen("Confirm for");
                if (!when.empty()) tools.run({"confirm", n, when[0], when[1]});
            });
        });
        choice("Decline...", [=] { perform([=] { if (sure("Decline this request?")) tools.run({"decline", n}); }); });
    }
    if (e.appointment && confirmed && started) {
        choice("Complete, and book a follow-up...", [=] { runWith({"complete", n}); });
    }
    if (e.appointment && completed) {
        choice("Book a follow-up...", [=] {
            perform([=] {
                std::istringstream words(tools.ask("Follow-up (2w for the same time in two weeks, or 2027-01-31 14:30; Enter for none):"));
                Args command = {"followup", n};
                for (std::string w; words >> w;) command.push_back(w);
                if (command.size() > 2) tools.run(command);
            });
        });
    }
    if (e.appointment && (completed || (confirmed && started)) && tools.hasNotes()) {
        choice("Notes...", [=] { if (perform([=] { tools.openNotes(id); }, false)) go(Kind::Notes, id); });
    }
    if (e.appointment && (pending || confirmed)) {
        choice(repeats ? "Move only this one..." : "Move...", [=] {
            perform([=] {
                Args when = askWhen("Move to");
                if (!when.empty()) tools.run({"move", n, when[0], when[1]});
            });
        });
    }
    if (e.appointment && repeats && (pending || confirmed) && !started) {
        choice("Move this and all later ones...", [=] {
            perform([=] {
                Args when = askWhen("Move this one to");
                if (!when.empty()) tools.run({"move", n, when[0], when[1], "following"});
            });
        });
    }
    if (e.appointment && (confirmed || completed)) {
        choice(repeats ? "Add more dates..." : "Repeat...", [=] {
            perform([=] {
                std::string how = repeats ? "-" : tools.ask("How often? daily, weekly, biweekly, monthly, or 3w (Enter for no change):");
                if (how.empty()) return;
                std::string end = tools.ask("How many more, or until which date (2027-12-31)?");
                if (end.empty()) return;
                tools.run(repeats ? Args{"extend", n, end} : Args{"repeat", n, how, end});
            });
        });
    }
    if (repeats) choice("See all dates", [=] { go(Kind::Dates, id); });
    if (e.appointment && confirmed) {
        choice(repeats ? "Cancel only this one..." : "Cancel...", [=] { perform([=] { if (sure("Cancel this appointment?")) tools.run({"cancel", n}); }); });
        if (repeats && !started) {
            choice("Cancel this and all later ones...", [=] {
                perform([=] { if (sure("Cancel this appointment and all later ones?")) tools.run({"cancel", n, "following"}); });
            });
        }
    }
    if (e.appointment) choice("All appointments of client " + clientNumber(e.clientId), [=] { go(Kind::Client, e.clientId); });
    if (e.appointment && e.clientAppointments > 1) {
        choice("This is somebody else with the same name...", [=] {
            perform([=] { if (sure("Give the client of #" + n + " a number of their own, apart from the other appointments?")) tools.run({"newclient", n}); });
        });
    }
    if (e.appointment && !e.name.empty()) {
        choice("This is a client who already has a number...", [=] {
            perform([=] {
                std::string other = tools.ask("Their number, such as C7 (Enter for no change):");
                if (!other.empty()) tools.run({"sameclient", other, clientNumber(e.clientId)});
            });
        });
    }
    if (e.appointment && (completed || e.status == "declined" || e.status == "cancelled")) choice("Undo: reopen", [=] { runWith({"reopen", n}); });
    for (const auto& o : overlapping(db, id)) {
        if (pending && o.status == "pending") continue;  // one of them is confirmed instead
        const std::string other = std::to_string(o.id);
        choice("Keep both this and #" + other, [=] { runWith({"allow", n, other}); });
    }
    for (const auto& u : unsentEmails(db)) {
        if (u.id == id) choice("The client has been told", [=] { runWith({"told", n}); });
    }
    return p;
}

StaffMenu::View StaffMenu::toolsPage() {
    View p;
    p.lines = {theme::pageTitle("Tools", color), theme::rule(screen->width(), color)};
    auto source = [=](const std::string& command, const std::string& where) {
        perform([=] {
            std::string name = tools.ask("Name for it (Enter for no change):");
            if (name.empty()) return;
            std::string from = tools.ask(where);
            if (from.empty()) return;
            std::string use = tools.ask("Is it busy time, or requests from clients? Type busy or requests:");
            tools.run({command, name, from, use});
        });
    };
    addChoice(p, "Import a calendar file...", [=] { source("import", "The file:"); });
    addChoice(p, "Export the schedule to a calendar file...", [=] {
        perform([=] {
            std::string file = tools.ask("File to create, e.g. schedule.ics (Enter for none):");
            if (!file.empty()) tools.run({"export", file});
        });
    });
    addChoice(p, "Calendars and booking sites", [=] { go(Kind::Sources); });
    addChoice(p, "Add an online calendar...", [=] { source("add", "Its address (https://...):"); });
    addChoice(p, "Check all online calendars now", [=] { runWith({"sync"}); });
    addChoice(p, "Office hours...", [=] { go(Kind::Hours); });
    addChoice(p, "Booking rules...", [=] {
        perform([=] {
            tools.run({"rules"});
            std::string rule = tools.ask("\nRule to change: length, notice or horizon (Enter for no change):");
            if (!rule.empty()) tools.run({"rules", rule, tools.ask("New number:")});
        });
    });
    if (tools.administrator()) addChoice(p, "What everyone did...", [=] { go(Kind::Activity); });
    if (tools.hasNotes()) {
        addChoice(p, "Who used the notes...", [=] { if (perform([=] { tools.openNotes(0); }, false)) go(Kind::AccessLog); });
    } else if (tools.administrator()) {
        addChoice(p, "Keep the notes on this machine...", [=] { runWith({"notes-setup"}); });
    }
    p.footer = {{"↑ ↓ choose", 0}, {"Enter do it", kEnter}, {"F10 menus", kF10}, {"q back", 'q'}};
    return p;
}

StaffMenu::View StaffMenu::sourcePage(int id) {
    View p;
    const std::string n = std::to_string(id);
    Result r = db.query("SELECT name, enabled FROM calendar_sources WHERE id = $1 AND administrator_id = $2", {id, db.administrator});
    p.footer = {{"↑ ↓ choose", 0}, {"Enter do it", kEnter}, {"F10 menus", kF10}, {"q back", 'q'}};
    if (r.rows() == 0) {
        p.lines = {"It has been removed."};
        return p;
    }
    p.lines = {theme::pageTitle(r.text(0, "name"), color), theme::rule(screen->width(), color)};
    if (r.boolean(0, "enabled")) addChoice(p, "Pause", [=] { runWith({"disable", n}); });
    else addChoice(p, "Resume", [=] { runWith({"enable", n}); });
    addChoice(p, "Remove...", [=] { runWith({"remove", n}); });  // asks by itself
    return p;
}

StaffMenu::View StaffMenu::clientPage(int id) {
    View p;
    const std::string number = clientNumber(id);
    p.footer = {{"↑ ↓ choose", 0}, {"Enter do it", kEnter}, {"F10 menus", kF10}, {"q back", 'q'}};
    addText(p, tools.capture({"client", number}), Kind::Entry);
    p.lines.push_back("");
    addChoice(p, "Book a follow-up for " + number + "...", [=] {
        perform([=] {
            std::istringstream words(tools.ask("When? (2w for two weeks after the last visit, or 2027-01-31 14:30; Enter for none):"));
            Args command = {"followup", number};
            for (std::string w; words >> w;) command.push_back(w);
            if (command.size() > 2) tools.run(command);
        });
    });
    return p;
}

/// Two weeks of open times, each of which can be booked.
StaffMenu::View StaffMenu::openPage() {
    View p;
    Settings s = loadSettings(db);
    s.minNoticeMinutes = 0;
    s.horizonDays = 100000;
    const auto open = loadAvailability(db, s, shown, 14);
    p.lines = {theme::pageTitle("Open times from " + formatLongDate(shown), color), theme::rule(screen->width(), color)};
    size_t most = 1;
    for (const auto& day : open) most = std::max(most, day.size());
    const int left = 13 * screen->width() / 80, room = screen->width() - left;
    const int across = std::max(1, std::min(room / 10, static_cast<int>(most))), each = room / across;
    for (int d = 0; d < 14; ++d) {
        std::string line = theme::paint(color, theme::kSubheading, fit(formatDate(addDays(shown, d)), left));
        if (open[d].empty()) line += theme::paint(color, theme::kMuted, "nothing open");
        for (size_t i = 0; i < open[d].size(); ++i) {
            if (i && i % across == 0) {
                p.lines.push_back(line);
                line = std::string(left, ' ');
            }
            const Instant t = open[d][i];
            const std::string text = formatTime(t);
            p.spots.push_back({static_cast<int>(p.lines.size()), left + static_cast<int>(i % across) * each, displayWidth(text),
                               [this, t] { runWith({"new", isoDate(localDate(t)), clockValue(minuteOfDay(t))}); }});
            line += theme::paint(color, theme::kAccent, fit(text, each));
        }
        p.lines.push_back(line);
    }
    p.lines.push_back("");
    p.lines.push_back(theme::paint(color, theme::kMuted, "  Choose a time to book it."));
    p.footer = {{"n later", 'n'}, {"p earlier", 'p'}, {"t today", 't'}, {"g date", 'g'}, {"Enter book", kEnter}, {"F10 menus", kF10}, {"q back", 'q'}};
    return p;
}

static const char* kWeekdays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

void StaffMenu::askHours(const std::string& which, const std::string& name, const std::string& now, bool single) {
    perform([=] {
        std::cout << "Office hours " << (single ? "on " : "every ") << name << ": " << now << "\n\n";
        std::istringstream words(tools.ask(std::string("New hours, such as 9-5, 9-12 1-5 with a break, or closed") +
                                           (single ? ", or usual for those of the weekday" : "") + " (Enter for no change):"));
        Args command = {"hours", which};
        for (std::string w; words >> w;) command.push_back(w);
        if (command.size() > 2) tools.run(command);
    });
}

/// One open stretch of time: what can be booked in it, and what the day is like.
StaffMenu::View StaffMenu::openTimePage(const Place& place) {
    View p;
    Settings s = loadSettings(db);
    const Date day = localDate(place.from);
    const std::string weekdayName = kWeekdays[weekday(day)], now = hoursText(s.on(day));
    const bool special = s.special.count(day) > 0;
    s.minNoticeMinutes = 0;
    s.horizonDays = 100000;
    std::vector<Instant> slots;
    const auto all = loadAvailability(db, s, day, 1);
    for (Instant t : all[0]) if (t >= place.from && t < place.to) slots.push_back(t);

    p.lines.push_back(theme::bar(" ✦ Open  " + formatLongDate(day) + ", " + formatRange(place.from, place.to), screen->width(), color, theme::kEditorBar));
    p.lines.push_back("");
    p.lines.push_back(slots.empty() ? "Nothing is open here any more."
                                    : std::to_string(slots.size()) + (slots.size() == 1 ? " appointment of " : " appointments of ") + std::to_string(s.appointmentMinutes) +
                                          " minutes can be booked. Choose a time to book it:");
    const int across = std::max(1, std::min((screen->width() - 2) / 12, std::max(6, static_cast<int>(slots.size())))), each = (screen->width() - 2) / across;
    for (size_t i = 0; i < slots.size(); ++i) {
        if (i % across == 0) p.lines.push_back("  ");
        const Instant t = slots[i];
        const std::string text = "░ " + formatTime(t) + " ";
        p.spots.push_back({static_cast<int>(p.lines.size()) - 1, 2 + static_cast<int>(i % across) * each, displayWidth(text),
                           [this, t] { runWith({"new", isoDate(localDate(t)), clockValue(minuteOfDay(t))}); }});
        p.lines.back() += paint("36", fit(text, each));
    }
    p.lines.push_back("");
    p.lines.push_back("Office hours  " + now + (special ? "  (on this day only)" : "  (every " + weekdayName + ")"));
    p.lines.push_back("");
    addText(p, tools.capture({"list", isoDate(day), "1"}), Kind::Entry);
    p.lines.push_back("");
    addChoice(p, "Change the office hours on this day only...", [=] { askHours(isoDate(day), formatLongDate(day), now, true); });
    addChoice(p, "Change the office hours of every " + weekdayName + "...", [=] {
        auto usual = s.hours.find(weekday(day));
        askHours(weekdayName, weekdayName, usual == s.hours.end() ? "closed" : hoursText(usual->second), false);
    });
    addChoice(p, "Show the whole day", [=] {
        start(Kind::Calendar);
        shown = day;
        view = "day";
    });
    p.firstChoice = 0;  // the keys start with the times
    p.footer = {{"↑ ↓ choose", 0}, {"Enter do it", kEnter}, {"F10 menus", kF10}, {"q back", 'q'}};
    return p;
}

/// The week as bars that can be changed, and the days that are different.
StaffMenu::View StaffMenu::hoursPage() {
    View p;
    const Settings s = loadSettings(db);
    p.lines.push_back(theme::pageTitle("Office hours of " + s.name, color));
    int from = 7 * 60, to = 19 * 60;
    for (const auto& day : s.hours) for (const auto& h : day.second) { from = std::min(from, h.opens); to = std::max(to, h.closes); }
    from = from / 60 * 60;
    to = (to + 59) / 60 * 60;
    // A column is an hour or a part of one.
    const int label = 12 * screen->width() / 80, hoursShown = (to - from) / 60, each = std::max(2, (screen->width() - label - 20) / hoursShown);
    const int thick = full ? std::max(1, std::min(4, (screen->rows() - 12 - static_cast<int>(s.special.size())) / 7 - 1)) : 1;
    std::string scale(label, ' ');
    for (int m = from; m < to; m += 60) scale += fit(std::to_string((m / 60 + 11) % 12 + 1), each);
    p.lines.push_back(theme::paint(color, theme::kMuted, scale));
    p.lines.push_back(std::string(label, ' ') + theme::rule(hoursShown * each, color));
    for (int i = 0; i < 7; ++i) {
        const int d = (i + 1) % 7;  // from Monday
        auto found = s.hours.find(d);
        const std::vector<Settings::Hours> hours = found == s.hours.end() ? std::vector<Settings::Hours>() : found->second;
        std::string bar;
        for (int column = 0; column < hoursShown * each; ++column) {
            const int m = from + column * 60 / each;
            const bool open = std::any_of(hours.begin(), hours.end(), [&](const Settings::Hours& h) { return h.opens <= m && m < h.closes; });
            bar += open ? theme::paint(color, theme::kAccent, "▓") : theme::paint(color, theme::kMuted, "·");
        }
        for (int again = 0; again < thick; ++again) {
            p.spots.push_back({static_cast<int>(p.lines.size()), 0, screen->width(), [=] { askHours(kWeekdays[d], kWeekdays[d], hoursText(hours), false); }, again == 0});
            const std::string summary = hours.empty() ? theme::paint(color, theme::kMuted, "closed") : shortHours(hours);
            p.lines.push_back(theme::paint(color, theme::kSubheading, fit(again ? "" : kWeekdays[d], label)) + bar + (again ? "" : "  " + summary));
        }
        if (thick > 1) p.lines.push_back("");
    }
    p.lines.push_back("");
    p.lines.push_back(theme::emphasize(color, theme::kAccentBold, "1", "Days that are different"));
    bool any = false;
    for (const auto& x : s.special) {
        const Date day = x.first;
        if (day < localDate(nowInstant())) continue;
        any = true;
        const std::string now = hoursText(x.second);
        p.spots.push_back({static_cast<int>(p.lines.size()), 0, screen->width(), [=] { askHours(isoDate(day), formatLongDate(day), now, true); }});
        p.lines.push_back("  " + theme::paint(color, theme::kSubheading, fit(formatDateYear(day), 20 * screen->width() / 80)) + now);
    }
    if (!any) p.lines.push_back(theme::paint(color, theme::kMuted, "  None, such as holidays"));
    p.lines.push_back("");
    const std::string addPlain = "  [ ▸ Add a day or several days... ]";
    const std::string addStyled = "  " + theme::paint(color, theme::kAccent, "[ ▸ ") + theme::paint(color, theme::kSubheading, "Add a day or several days...") +
                                  theme::paint(color, theme::kAccent, " ]");
    p.spots.push_back({static_cast<int>(p.lines.size()), 2, displayWidth(addPlain) - 2, [=] {
        perform([=] {
            const std::string first = tools.ask("First day, e.g. 2026-12-24 (Enter for none):");
            if (first.empty()) return;
            const std::string last = tools.ask("Last day (Enter for the same):");
            std::istringstream words(tools.ask("Hours, such as 9-12, or closed:"));
            Args command = {"hours", last.empty() ? first : first + ".." + last};
            for (std::string w; words >> w;) command.push_back(w);
            if (command.size() > 2) tools.run(command);
        });
    }});
    p.lines.push_back(addStyled);
    p.footer = {{"↑ ↓ choose", 0}, {"Enter change", kEnter}, {"F10 menus", kF10}, {"q back", 'q'}};
    return p;
}

StaffMenu::Args StaffMenu::commandFor(const Place& place) const {
    const std::string id = std::to_string(place.id);
    switch (place.kind) {
        case Kind::Calendar: return {view, isoDate(view == "day" ? shown : view == "week" ? weekStart(shown) : monthStart(shown))};
        case Kind::Open: return {"open", isoDate(shown), "14"};
        case Kind::OpenTime: return {"open", isoDate(localDate(place.from)), "1"};
        case Kind::Hours: return {"hours"};
        case Kind::Clients: return search.empty() ? Args{"clients"} : Args{"clients", search};
        case Kind::Requests: return {"pending"};
        case Kind::Conflicts: return {"conflicts"};
        case Kind::Finish: return {"complete"};
        case Kind::Series: return {"series"};
        case Kind::Dates: return {"series", id};
        case Kind::Sources: return {"sources"};
        case Kind::Entry: return {"show", id};
        case Kind::Client: return {"client", clientNumber(place.id)};
        case Kind::Activity: return {"activity"};
        default: return {"menu"};  // nothing about clients; notes are recorded when they are opened
    }
}

// -------------------------------------------------------------------------- notes

StaffMenu::View StaffMenu::notesPage(Place& place) {
    const int id = place.id;
    const Pages pages = tools.notesPages(id);
    if (place.page < 0) place.page = tools.pageOfSession(id);
    place.page = std::max(0, std::min(place.page, static_cast<int>(pages.size()) - 1));
    View p;
    const Page& shownPage = pages[place.page];
    p.lines.push_back(theme::bar(" " + shownPage.title, screen->width(), color, theme::kEditorBar));
    for (const auto& l : shownPage.lines) for (const auto& piece : wrapIndented(l, screen->width())) p.lines.push_back(piece);
    if (shownPage.lines.empty()) p.lines.push_back(place.page + 1 < static_cast<int>(pages.size()) ? "No notes yet. Press → for those of earlier sessions." : "No notes yet");
    p.actions = {{"Write a note...", "w", [=] { write(id, NoteSection::General); }},
                 {"Write about interventions...", "v", [=] { write(id, NoteSection::Interventions); }}};
    if (place.page + 1 < static_cast<int>(pages.size())) p.footer.push_back({"→ older", kRight});
    if (place.page > 0) p.footer.push_back({"← newer", kLeft});
    for (const Button& b : {Button{"w write a note for #" + std::to_string(id), 'w'}, {"v interventions", 'v'}, {"F10 menus", kF10}, {"q back", 'q'}}) p.footer.push_back(b);
    p.firstChoice = 0;  // nothing to choose between on the page itself
    return p;
}

void StaffMenu::openSession() {
    const int id = session;
    if (perform([=] { tools.openNotes(id); }, false)) go(Kind::Notes, id);
}

std::string StaffMenu::whose() const {
    for (const auto& x : schedules) if (x.id == db.administrator) return x.name;
    return "";
}

void StaffMenu::write(int id, NoteSection section) {
    checkCanAddNote(db, id);  // before anything is typed
    // What was written before stays in view.
    Pages earlier = tools.notesPages(id);
    earlier.erase(std::remove_if(earlier.begin(), earlier.end(), [](const Page& p) { return p.lines.empty(); }), earlier.end());
    auto text = writeText(*screen, std::string(section == NoteSection::Interventions ? "Interventions" : "Note") + " for #" + std::to_string(id), earlier,
                          tools.lockSeconds, tools.unlockAgain);
    full = screen->isFull();
    active = nowInstant();
    if (!text) {
        message = "Nothing was saved.";
        return;
    }
    while (true) {
        try {
            tools.saveNote(id, section, *text);
            message = "The note was saved.";
            return;
        } catch (const std::exception& e) {
            // What was written must not be lost because of a passing problem.
            bool again = false;
            const std::string why = e.what();
            perform([&] { again = tools.ask("The note could not be saved: " + why + "\nType lose to give it up, or press Enter to try again:") != "lose"; }, false);
            if (!again) return;
        }
    }
}

// ------------------------------------------------------------------------- events

void StaffMenu::key(int k, const View& p) {
    Place& here = places.back();
    const bool calendar = here.kind == Kind::Calendar;
    const int jump = view == "day" ? 7 : view == "week" ? 4 : 12;

    // Moves the focus to the next or previous spot that the keys stop at.
    auto choose = [&](int direction) {
        const int n = static_cast<int>(p.spots.size());
        int i = here.focus >= 0 ? here.focus : direction < 0 ? n : p.firstChoice >= 0 ? p.firstChoice - 1 : -1;
        for (i += direction; i >= 0 && i < n; i += direction) {
            if (p.spots[i].stop) { here.focus = i; return; }
        }
    };

    if (here.kind == Kind::Menu && k == 'n' && session) {
        openSession();
        return;
    }
    if (here.kind == Kind::Notes && (k == 'w' || k == 'v')) {
        write(here.id, k == 'w' ? NoteSection::General : NoteSection::Interventions);
        return;
    }
    if (here.kind == Kind::Clients && k == '/') {
        perform([this] { search = tools.ask("Part of a name, number or address (Enter for all):"); }, false);
        return;
    }
    if (here.kind == Kind::Open && (k == 'n' || k == 'p' || k == 't')) {
        shown = k == 't' ? localDate(nowInstant()) : addDays(shown, k == 'n' ? 14 : -14);
        here.focus = -1;
        here.scroll = 0;
        return;
    }
    if (here.kind == Kind::Open && k == 'g') {
        perform([this] {
            std::string text = tools.ask("From which date (2027-03-15, tomorrow, +6w):");
            if (!text.empty()) shown = tools.date(text);
        }, false);
        return;
    }
    if (here.kind == Kind::Notes && (k == kRight || k == kLeft)) {  // the page itself keeps to those there are
        here.page = std::max(0, here.page + (k == kRight ? 1 : -1));
        here.scroll = 0;
        return;
    }
    if (here.kind == Kind::Notes && (k == kPageDown || k == kPageUp || k == ' ' || k == kDown || k == kUp)) {
        const Pages pages = tools.notesPages(here.id);
        const int visible = std::max(1, screen->rows() - 2), rows = k == kDown ? 1 : k == kUp ? -1 : k == kPageUp ? 1 - visible : visible - 1;
        turnPages(here.page, here.scroll, rows, visible, static_cast<int>(pages.size()), [&](int i) {
            int n = 1;
            for (const auto& l : pages[i].lines) n += static_cast<int>(wrapIndented(l, screen->width()).size());
            return n;
        });
        return;
    }
    if (k == 'f') {
        full = !full;
        screen->setFull(full);
        here.scroll = 0;
        here.focus = -1;
        return;
    }
    if (k == 3 || k == 4) {  // Ctrl-C, Ctrl-D
        finished = true;
        exit = Exit::Commands;
    } else if (k == 'q' || k == kEscape) {
        back();
    } else if (k == kEnter) {
        if (here.focus >= 0 && here.focus < static_cast<int>(p.spots.size())) {
            auto chosen = p.spots[here.focus].go;
            chosen();
        } else if (calendar) {
            back();
        }
    } else if (k == kTab) choose(1);
    else if (k == kBackTab) choose(-1);
    else if (k == '0') start(Kind::Menu);
    else if (k == '1') {
        start(Kind::Calendar);
        shown = localDate(nowInstant());
    }
    else if (k == '2') start(Kind::Requests);
    else if (k == '3') start(Kind::Conflicts);
    else if (k == '4') start(Kind::Finish);
    else if (k == '5') start(Kind::Series);
    else if (k == '6') runWith({"new"});
    else if (k == '7') start(Kind::Tools);
    else if (k == '8' || k == '9') {
        if (here.kind != Kind::Menu) return;  // not where the screen does not show them
        finished = true;
        exit = k == '8' ? Exit::Commands : Exit::Quit;
    } else if (calendar && k == 'h') {
        go(Kind::Hours);
    } else if (calendar && (k == kPageDown || k == kPageUp) && static_cast<int>(p.lines.size()) > screen->rows() - 2) {
        here.scroll += (k == kPageDown ? 1 : -1) * (screen->rows() / 2);  // a month on a small screen
    } else if (calendar) {
        if (k == kRight || k == 'n' || k == ' ') turn(1);
        else if (k == kLeft || k == 'p') turn(-1);
        else if (k == kDown || k == kPageDown) turn(jump);
        else if (k == kUp || k == kPageUp) turn(-jump);
        else if (k == 'd' || k == 'w' || k == 'm') {
            view = k == 'd' ? "day" : k == 'w' ? "week" : "month";
            here.focus = -1;
            here.scroll = 0;
        } else if (k == 't') {
            shown = localDate(nowInstant());
            here.focus = -1;
        } else if (k == 'g') {
            perform([this] {
                std::string text = tools.ask("Go to (2027-03-15, 2027-03, tomorrow, +6w, +3m):");
                if (!text.empty()) shown = tools.date(text);
            }, false);
        }
    } else if (k == kDown || k == 'j') choose(1);
    else if (k == kUp || k == 'k') choose(-1);
    else if (k == kPageDown) here.scroll += screen->rows() / 2;
    else if (k == kPageUp) here.scroll -= screen->rows() / 2;
}

StaffMenu::Exit StaffMenu::loop() {
    screen.reset(new TerminalScreen);
    screen->setFull(full);
    screen->setColor(color);
    struct Leave { std::unique_ptr<TerminalScreen>& s; ~Leave() { s.reset(); } } leave{screen};
    finished = false;
    counted = 0;
    recorded.clear();
    open_ = chosen = -1;
    View p;
    active = nowInstant();
    if (writeFirst) {
        const NoteSection section = *writeFirst;
        writeFirst.reset();
        try {
            write(places.back().id, section);
        } catch (const std::exception& e) {
            message = e.what();
        }
    }
    bool stale = true;  // whether the page must be read again; not for moving about in a menu
    while (!finished) {
        if (stale) {
            try {
                count();
                // Recorded before it is shown, and once, not each time it is drawn.
                const Args now = commandFor(places.back());
                if (now != recorded) {
                    tools.viewed(now);
                    recorded = now;
                }
                p = page();
                menus = makeMenus(p);
            } catch (const std::exception& e) {  // the database went away; keep the screen, and try again on the next key
                p = View();
                p.lines = wrap(e.what(), screen->width());
                p.footer = {{"any key: try again", 0}, {"q back", 'q'}};
            }
        }
        stale = true;
        Place& here = places.back();

        // Lay out the bar, as much of the page as fits, and the footer.
        struct Area { int column, width, key; };
        std::vector<Area> buttons;
        std::string footer = " ";
        for (const auto& b : p.footer) {
            if (footer.size() > 1) footer += " │ ";
            if (b.key && message.empty()) buttons.push_back({displayWidth(footer), displayWidth(b.label), b.key});
            footer += b.label;
        }
        const int bottom = screen->rows() - 1, room = std::max(1, screen->rows() - 2), length = static_cast<int>(p.lines.size());
        if (here.focus >= static_cast<int>(p.spots.size())) here.focus = -1;
        // On a page of actions nothing is chosen at first, so that pressing Enter once too
        // often does not confirm or cancel anything.
        if (here.focus < 0 && !p.arrowsTurnPages && p.firstChoice < 0) {
            for (size_t i = 0; i < p.spots.size() && here.focus < 0; ++i) if (p.spots[i].stop) here.focus = static_cast<int>(i);
        }
        const bool overflow = length > room;
        // Scroll to the focus when it moves, not when the user scrolls away from it.
        if (here.focus >= 0 && here.focus != here.focusShown) {
            const int line = p.spots[here.focus].line;
            if (line < here.scroll) here.scroll = line;
            if (line >= here.scroll + room) here.scroll = line - room + 1;
        }
        here.focusShown = here.focus;
        here.scroll = std::max(0, std::min(here.scroll, length - room));

        // The letter that opens a menu is underlined; the bar uses the serene slate-blue header in color mode.
        std::string bar = color ? std::string("\033[") + theme::kTopBar + "m" : "\033[7m";
        int barWidth = 0;
        for (const auto& m : menus) {
            const size_t at = m.title.find_first_of(std::string{m.key, static_cast<char>(m.key - 32)});
            const std::string keyOpen = color ? "\033[1;96;4m" : "\033[4m";
            const std::string keyClose = color ? "\033[24;22;97m" : "\033[24m";
            bar += " " + m.title.substr(0, at) + keyOpen + m.title.substr(at, 1) + keyClose + m.title.substr(at + 1) + " ▾ ";
            barWidth += displayWidth(m.title) + 4;
        }
        // At the end of the bar: whose schedule it is, if there is a choice, and the button
        // for the full screen.
        const int rest = std::max(0, screen->width() - barWidth);
        std::string button = full ? "[80 columns]" : "[Full screen]";
        const int nameWidth = schedules.size() > 1 ? displayWidth(whose()) + 2 : 0;  // the name matters more than a long button
        if (displayWidth(button) + nameWidth + 1 > rest) button = full ? "[80]" : "[Full]";
        if (displayWidth(button) > rest) button.clear();
        const int buttonAt = screen->width() - displayWidth(button);
        const std::string name = schedules.size() > 1 && nameWidth + displayWidth(button) <= rest ? whose() + "  " : "";
        const std::string rightSide = color ? std::string("\033[96;44m") + name + button : name + button;
        std::vector<std::string> lines = {bar + std::string(std::max(0, rest - displayWidth(name) - displayWidth(button)), ' ') + rightSide + "\033[0m"};
        for (int i = 0; i < room; ++i) lines.push_back(here.scroll + i < length ? p.lines[here.scroll + i] : "");
        const char* footerCode = theme::kFooterBar;
        if (!message.empty()) {
            footerCode = message.find("saved") != std::string::npos ? theme::kFooterSuccess : theme::kFooterNotice;
            footer = " " + message;
        } else if (overflow) {
            const std::string pos = "(" + std::to_string(std::min(here.scroll + room, length)) + "/" + std::to_string(length) + ") ";
            const int gap = screen->width() - displayWidth(footer) - displayWidth(pos);
            footer += (gap > 1 ? std::string(gap, ' ') : "  ") + pos;
        }
        lines.push_back(theme::bar(footer, screen->width(), color, footerCode));
        message.clear();
        int row = 0, column = 0, width = 0;
        if (here.focus >= 0) {
            const Spot& f = p.spots[here.focus];
            const int at = f.line - here.scroll;
            if (at >= 0 && at < room) { row = at + 1; column = f.column; width = f.width; }
        }
        screen->draw(lines, row, column, width, drawnMenu());

        // Wait for something that changes what is shown.
        while (true) {
            const Event e = screen->next(false, std::min(60, tools.lockSeconds) * 1000);
            if (e.kind == Event::Refresh) {
                if (nowInstant() - active >= tools.lockSeconds) {
                    tools.lockNotes();
                    if (here.kind == Kind::Notes || here.kind == Kind::AccessLog) {
                        closeMenu();
                        back();
                        message = "The notes were closed because nobody used them for a while.";
                        break;
                    }
                }
            } else {
                active = nowInstant();
            }
            try {
                if (e.kind == Event::Closed) {
                    finished = true;
                    exit = Exit::Quit;
                } else if (e.kind == Event::Refresh) {
                    screen->measure();
                } else if (e.kind == Event::Key) {
                    const bool wasOpen = open_ >= 0;
                    if (!menuKey(e.key)) key(e.key, p);
                    else if (open_ >= 0 || (wasOpen && e.key != kEnter)) stale = false;
                } else if (e.kind == Event::Move) {
                    if (open_ < 0) continue;
                    const int title = e.row == 0 ? menuAt(e.column) : -1, item = itemAt(e.row, e.column);
                    if (title >= 0 && title != open_) openMenu(title, -1);
                    else if (item >= 0 && item != chosen) { chosen = item; justOpened = false; }
                    else continue;
                    stale = false;
                } else if (e.kind == Event::Click && open_ < 0 && e.row == 0 && !button.empty() && e.column >= buttonAt) {
                    key('f', p);
                } else if (e.kind == Event::Press) {
                    const int title = e.row == 0 ? menuAt(e.column) : -1;
                    if (title < 0 || title == open_) continue;
                    openMenu(title, -1);
                    justOpened = true;  // letting go over the title leaves it open
                    stale = false;
                } else if (e.kind == Event::Click && (open_ >= 0 || e.row == 0)) {
                    const int item = itemAt(e.row, e.column);
                    if (item >= 0) {
                        choose(Item(menus[open_].items[item]));
                    } else if (justOpened) {
                        justOpened = false;
                        continue;
                    } else {
                        closeMenu();
                        stale = false;
                    }
                } else if (e.kind == Event::WheelUp || e.kind == Event::WheelDown) {
                    if (open_ >= 0) continue;
                    const int direction = e.kind == Event::WheelUp ? -1 : 1;
                    if (overflow) here.scroll += 3 * direction;
                    else if (p.arrowsTurnPages) turn(direction);
                } else if (e.kind == Event::Click) {
                    auto inside = [&](int r, int c, int w) { return e.row == r && e.column >= c && e.column < c + w; };
                    int pressed = 0;
                    for (const auto& b : buttons) if (inside(bottom, b.column, b.width)) pressed = b.key;
                    if (pressed) {
                        if (!menuKey(pressed)) key(pressed, p);
                    } else {
                        for (size_t i = 0; i < p.spots.size(); ++i) {
                            const Spot& s = p.spots[i];
                            const int line = s.line - here.scroll;
                            if (line < 0 || line >= room || !inside(line + 1, s.column, s.width)) continue;
                            if (s.stop) here.focus = static_cast<int>(i);
                            auto act = s.go;
                            act();
                            break;
                        }
                    }
                }
            } catch (const std::exception& error) {
                message = error.what();
            }
            break;
        }
    }
    return exit;
}
