#ifndef TERMINALSCREEN_H
#define TERMINALSCREEN_H

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#include "Platform.h"

// A full-screen terminal with keyboard and mouse, using the standard xterm sequences.

enum KeyCode { kEnter = '\r', kTab = '\t', kEscape = 27, kUp = 1000, kDown, kLeft, kRight, kPageUp, kPageDown, kHome, kEnd, kBackTab, kF10, kDelete };

struct Event {
    enum Kind { Key, Text, Press, Click, Move, WheelUp, WheelDown, Refresh, Closed } kind;
    int key = 0;              ///< a KeyCode, or a character in lower case
    int row = 0, column = 0;  ///< of the mouse, from 0
    std::string text = "";    ///< of Text: one character, exactly as typed
};

/// Takes the next event off the front of `input`. Returns nothing if there is none, or
/// only part of one; `complete` says that no more of it is coming, which is how a lone
/// Escape is told from the start of an arrow key. With `writing`, characters come as Text.
std::optional<Event> decodeEvent(std::string& input, bool complete, bool writing = false);

// Text that may contain color codes, which take no room.
std::string withoutCodes(const std::string& s);
std::string clip(const std::string& s, int width);                   ///< cuts, never pads
std::vector<std::string> wrap(const std::string& s, int width);      ///< between words if it can; at least one line
std::vector<std::string> wrapIndented(const std::string& s, int width);  ///< the rest indented like the beginning
std::string columns(const std::string& s, int column, int width);    ///< a piece, without codes

/// Takes over the terminal for as long as it exists. Standard input and output must be one.
class TerminalScreen {
public:
    TerminalScreen();
    ~TerminalScreen();
    TerminalScreen(const TerminalScreen&) = delete;
    TerminalScreen& operator=(const TerminalScreen&) = delete;

    int rows() const { return height; }
    /// 80 columns, or the whole window in full screen.
    int width() const { return full ? breadth : std::min(breadth, kWidth); }
    bool isFull() const { return full; }
    void setFull(bool on) { full = on; }
    bool hasColor() const { return color; }
    void setColor(bool on) { color = on; }
    void measure();
    /// Text that lies on top of the lines, such as an open menu.
    struct Overlay { int row, column; std::string text; };
    /// Shows these lines from the top, with one stretch of a line highlighted if its width is not 0.
    void draw(const std::vector<std::string>& lines, int row = 0, int column = 0, int highlighted = 0, const std::vector<Overlay>& overlays = {});
    /// Whether to report the mouse moving, not only its buttons.
    void followMouse(bool on);
    void showCursor(int row, int column);
    void hideCursor();
    /// Waits for something to happen. Refresh comes after a resize, and when nothing happened
    /// for a while.
    Event next(bool writing = false, int milliseconds = 60000);
    bool hasInput() const;  ///< whether next() would return at once
    /// Gives the terminal back for ordinary lines of text, on an empty screen.
    void pause();
    void resume();

private:
    mutable platform::RawConsole console;
    std::string input;
    int height = 24, breadth = 80;
    bool active = false, full = false, color = true;
    static constexpr int kWidth = 80;
};

#endif
