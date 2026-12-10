#ifndef STAFFMENU_H
#define STAFFMENU_H

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "CalendarView.h"
#include "Notes.h"
#include "StaffSchedule.h"
#include "TerminalScreen.h"
#include "TextEditor.h"

/// The full-screen side of the staff application: drop-down menus, calendars and lists, for
/// mouse and keyboard. Whatever it does, it does by running the same commands that can be typed.
class StaffMenu {
public:
    using Args = std::vector<std::string>;
    /// What a command printed, and which of its lines are about which ID.
    struct Captured {
        std::string text;
        std::vector<std::pair<int, int>> rows;  ///< line, ID
    };
    struct Tools {
        std::function<void(const Args&)> run;          ///< may ask questions and throw
        std::function<Captured(const Args&)> capture;  ///< for commands that only show something
        std::function<std::string(const std::string&)> ask;
        std::function<void(const Args&)> viewed;       ///< records that the page for a command was opened
        std::function<Date(const std::string&)> date;  ///< reads a date; throws UserError
        /// The schedules that can be worked on, with how many things wait on each.
        struct Schedule { int id; std::string name; int waiting; };
        std::function<std::vector<Schedule>()> schedules;
        std::function<void(int)> workOn;
        // Notes: for administrators on the administrator's machine.
        std::function<bool()> administrator;           ///< whether one is signed in
        std::function<bool()> hasNotes;                ///< ... and this is that machine
        std::function<void(int)> openNotes;            ///< asks for the passphrase if needed, and records the access; throws
        /// A page for each session of the client that has notes, and for this one, the most
        /// recent first. Throws unless opened.
        std::function<Pages(int)> notesPages;
        std::function<int(int)> pageOfSession;         ///< which of them is about this appointment
        std::function<int()> currentSession;           ///< the appointment taking place now, or 0
        std::function<void(int, NoteSection, const std::string&)> saveNote;
        std::function<std::string()> accessLog;
        std::function<void()> lockNotes;
        std::function<bool()> unlockAgain;             ///< asks for the passphrase; false if it was wrong
        int lockSeconds = 3600;
    };
    enum class Exit { Commands, Quit };

    StaffMenu(Database& db, Tools tools, const std::string& user, bool color) : db(db), tools(tools), user(user), color(color) {}

    Exit open();  ///< at the main menu
    int width() const { return screen ? screen->width() : 80; }
    /// At a calendar, "day", "week" or "month". Both are updated to where the user left it.
    Exit openCalendar(std::string& view, Date& shown);
    Exit openNotes(int id);  ///< already unlocked, with tools.openNotes
    Exit writeNote(int id, NoteSection section);

private:
    enum class Kind { Menu, Help, Calendar, Requests, Conflicts, Finish, Series, Dates, Tools, Sources, Source, Entry, Notes, AccessLog, Clients, Client, Open, OpenTime, Hours, Activity };
    struct Place { Kind kind; int id = 0; int scroll = 0; int focus = -1; int focusShown = -1; int page = -1; Instant from = 0, to = 0; };
    /// Something on the page that can be clicked, or reached with the keys and Enter.
    struct Spot {
        int line, column, width;
        std::function<void()> go;
        bool stop = true;  ///< false: for the mouse only
    };
    struct Button { std::string label; int key; };
    struct Item { std::string label, hint; std::function<void()> go; };
    struct Menu { std::string title; char key; std::vector<Item> items; };
    struct View {
        std::vector<std::string> lines;
        std::vector<Spot> spots;
        std::vector<Button> footer;
        std::vector<Item> actions;  ///< what can be done with what is shown
        bool arrowsTurnPages = false;
        int firstChoice = -1;  ///< the first action, where the keys start
    };

    Database& db;
    Tools tools;
    std::string user;
    bool color;
    std::unique_ptr<TerminalScreen> screen;
    std::vector<Place> places;
    std::string view = "day";
    Date shown = localDate(nowInstant());
    std::string message, search;
    Args recorded;  ///< the page that was recorded last
    bool finished = false;
    bool full = false;  ///< the whole window instead of 80 columns
    Exit exit = Exit::Commands;
    Instant counted = 0;
    int requests = 0, conflicts = 0, over = 0, session = 0;
    std::vector<Tools::Schedule> schedules;
    std::optional<NoteSection> writeFirst;  ///< to start with writing
    Instant active = 0;  ///< when the user last did something

    // The menu bar. No menu is open while `open_` is -1.
    std::vector<Menu> menus;
    int open_ = -1, chosen = -1;
    bool justOpened = false;  ///< by the button that is still held down

    Exit loop();
    void count();
    std::vector<Menu> makeMenus(const View& p);
    int menuColumn(int menu) const;
    int menuWidth(int menu) const;
    int menuAt(int column) const;          ///< the title at a column of the bar, or -1
    int itemAt(int row, int column) const;  ///< the item of the open menu, or -1
    void openMenu(int menu, int item);
    void closeMenu();
    void choose(const Item& item);
    bool menuKey(int key);  ///< false if it was not for the menus
    std::vector<TerminalScreen::Overlay> drawnMenu() const;
    View page();
    View plainPage();
    View menuPage();
    View calendarPage();
    View listPage(const std::string& title, const Args& command, const std::string& hint, Kind opens = Kind::Entry);
    View entryPage(int id);
    View toolsPage();
    View sourcePage(int id);
    View clientPage(int id);
    View notesPage(Place& place);
    View openPage();
    View openTimePage(const Place& place);
    View hoursPage();
    /// Asks for the hours of a weekday ("mon") or a day, and sets them.
    void askHours(const std::string& which, const std::string& name, const std::string& now, bool single);
    Args commandFor(const Place& place) const;  ///< what is recorded when a page is opened
    void write(int id, NoteSection section);
    void openSession();
    std::string whose() const;

    void key(int k, const View& p);
    void turn(int pages);
    void go(Kind kind, int id = 0);
    void start(Kind kind);
    void back();
    /// Runs a command on an empty screen, where it can ask and answer in ordinary lines.
    /// Returns whether it succeeded.
    bool perform(const std::function<void()>& what, bool wait = true);
    void runWith(const Args& command);
    Args askWhen(const std::string& question);
    bool sure(const std::string& question);
    /// In full screen, leaves room between the lines of a page that has few.
    void spread(View& p) const;
    void addText(View& p, const Captured& c, Kind opens);
    void addChoice(View& p, const std::string& label, std::function<void()> go);
    std::string paint(const char* code, const std::string& s) const { return color ? std::string("\033[") + code + "m" + s + "\033[0m" : s; }
};

#endif
