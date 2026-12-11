#ifndef TERMINALTHEME_H
#define TERMINALTHEME_H

#include <algorithm>
#include <string>

#include "CalendarView.h"

// Shared visual styling for QuantaSerene's terminal interface.
// Uses standard ANSI SGR codes so the interface adapts cleanly to both dark and light
// terminal themes, and degrades gracefully when color is disabled (e.g., NO_COLOR).
namespace theme {

// Semantic SGR palette (applied only when color is enabled).
inline constexpr const char* kAccent = "36";
inline constexpr const char* kAccentBold = "1;36";
inline constexpr const char* kAccentBright = "1;96";
inline constexpr const char* kHeading = "1;96";
inline constexpr const char* kSubheading = "1";
inline constexpr const char* kMuted = "2";
inline constexpr const char* kRule = "2;36";
inline constexpr const char* kBorder = "36";

inline constexpr const char* kSuccess = "32";
inline constexpr const char* kSuccessBold = "1;32";
inline constexpr const char* kWarning = "33";
inline constexpr const char* kWarningBold = "1;33";
inline constexpr const char* kDanger = "1;31";
inline constexpr const char* kDangerBadge = "1;97;41";

inline constexpr const char* kTopBar = "97;44";
inline constexpr const char* kTopBarActive = "1;30;106";
inline constexpr const char* kTopBarMeta = "96;44";
inline constexpr const char* kFooterBar = "97;100";
inline constexpr const char* kFooterSuccess = "1;30;42";
inline constexpr const char* kFooterNotice = "1;30;43";
inline constexpr const char* kFocus = "1;30;106";
inline constexpr const char* kToday = "1;30;46";
inline constexpr const char* kEditorBar = "1;97;44";
inline constexpr const char* kEditorWarn = "1;97;41";

/// Wraps `text` with an ANSI SGR sequence when `color` is enabled.
inline std::string paint(bool color, const char* code, const std::string& text) {
    return color && code && *code ? std::string("\033[") + code + "m" + text + "\033[0m" : text;
}

/// Applies structural emphasis (such as bold or reverse video) even in monochrome mode.
inline std::string emphasize(bool color, const char* colorCode, const char* monoCode, const std::string& text) {
    const char* chosen = color ? colorCode : monoCode;
    return chosen && *chosen ? std::string("\033[") + chosen + "m" + text + "\033[0m" : text;
}

/// Sequence used to highlight the currently focused spot or menu item.
inline const char* focusPrefix(bool color) {
    return color ? "\033[1;30;106m" : "\033[7m";
}

/// Horizontal divider rule of exactly `width` display columns.
inline std::string rule(int width, bool color, const std::string& glyph = "─") {
    const int n = std::max(0, width);
    std::string raw;
    raw.reserve(static_cast<size_t>(n) * glyph.size());
    for (int i = 0; i < n; ++i) raw += glyph;
    return paint(color, kRule, raw);
}

/// Full-width styled bar (top bar, title strip, or footer).
inline std::string bar(const std::string& text, int width, bool color, const char* colorCode = kTopBar) {
    return emphasize(color, colorCode, "7", fit(text, std::max(0, width)));
}

/// Styled keyboard shortcut badge such as `[1]` or `[n]`.
inline std::string keycap(const std::string& key, bool color) {
    return paint(color, kAccentBold, "[" + key + "]");
}

/// Semantic icon + label for an appointment or busy entry status.
inline std::string statusBadge(const std::string& status, bool color) {
    if (status == "pending") return paint(color, kWarning, "◆ pending");
    if (status == "confirmed") return paint(color, kSuccess, "● confirmed");
    if (status == "completed") return paint(color, kMuted, "✓ completed");
    if (status == "declined") return paint(color, kMuted, "✕ declined");
    if (status == "cancelled") return paint(color, kMuted, "✕ cancelled");
    if (status == "busy") return paint(color, kMuted, "◌ busy");
    return paint(color, kMuted, status);
}

/// Page heading title line with subtle icon accent.
inline std::string pageTitle(const std::string& title, bool color) {
    return emphasize(color, kHeading, "1", "✦ " + title);
}

}  // namespace theme

#endif
