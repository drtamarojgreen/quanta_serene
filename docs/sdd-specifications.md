# QuantaSerene Specification-Driven Development (SDD) Catalog

This document defines the formal behavioral specifications verified by QuantaSerene's executable SDD test suites (`make test-sdd`). Each specification ID (`SPEC-*`) maps one-to-one to a test case in `tests/test_sdd_*.cpp`.

---

## 1. Core Utilities, JSON, Time & Configuration (`tests/test_sdd_core.cpp`)

| Spec ID | Component | Behavioral Contract & Invariants |
|---|---|---|
| `SPEC-TXT-001` | `Text.cpp` | `trim()` strips leading/trailing ASCII whitespace (` \t\r\n\f\v`); `lower()` folds ASCII `A-Z` to `a-z` without mutating other bytes. |
| `SPEC-TXT-002` | `Text.cpp` | `escapeHtml()` escapes `&`, `<`, `>`, `"`, and `'` to their canonical HTML entities to prevent injection in web pages. |
| `SPEC-TXT-003` | `Text.cpp` | `cleanText()` drops NUL bytes, C0/C1 terminal control sequences, and invalid UTF-8 bytes, and enforces `maxBytes` without splitting multibyte UTF-8 characters. |
| `SPEC-TXT-004` | `Text.cpp` | `oneLine()` replaces `\n`, `\r`, and `\t` with spaces and applies `cleanText()`. |
| `SPEC-TXT-005` | `Text.cpp` | `validPhone()` requires `>= 7` digits, `<= 40` chars, and allowed phone symbols only; `validEmail()` requires single `@`, non-empty local part, domain dot, no trailing dot, no whitespace/HTML brackets, and `<= 254` chars. |
| `SPEC-JSON-001` | `Json.cpp` | `JsonValue::parseStrict()` parses objects, arrays, strings with escapes, numbers, booleans, and `null`. |
| `SPEC-JSON-002` | `Json.cpp` | `JsonValue::serialize()` produces valid JSON that round-trips losslessly through `parseStrict()`. |
| `SPEC-JSON-003` | `Json.cpp` | Malformed JSON (truncated objects, trailing commas, trailing garbage) returns `JsonType::Null` from `parse()` and throws `std::runtime_error` from `parseStrict()`. |
| `SPEC-TIME-001` | `TimeUtil.cpp` | `addDays()` handles leap years (e.g., 2024-02-29), non-leap years (2027-02-28 → 2027-03-01), and `weekday()` maps Sunday=0 through Saturday=6. |
| `SPEC-TIME-002` | `TimeUtil.cpp` | `parseDate()`, `parseTypedDate()` (respecting US vs. European `dayFirst`), `parseClock()`, and `parseDateTime()` reject invalid calendar dates/times and format canonical `isoDate()` / `utcStamp()`. |
| `SPEC-TIME-003` | `TimeUtil.cpp` | `DateStyle::named()` resolves `us`, `european`, and `iso`; `DateStyle::check()` rejects patterns missing day or month; `formatLongDate()` and `formatTime()` obey 12h/24h style settings. |
| `SPEC-CFG-001` | `Config.cpp` | `parseConfig()` handles UTF-8 BOM, comments (`#`/`;`), INI section headers, quotes, time bounds, `date_format` presets, `time_format` overrides, `administrators`, and database settings. |
| `SPEC-CFG-002` | `Config.cpp` | `parseConfig()` throws `std::runtime_error` on unknown keys, duplicate keys, non-hour `day_start`/`day_end`, inverted time ranges, relative `database_path`, or invalid `database_port`. |

---

## 2. Scheduling Engine, Office Hours, Recurrence & ICS Export (`tests/test_sdd_scheduling.cpp`)

| Spec ID | Component | Behavioral Contract & Invariants |
|---|---|---|
| `SPEC-HRS-001` | `OfficeHours.cpp` | `parseHours()` parses shorthand (`9-5`), split shifts (`9-12 1-5`), 24-hour ranges (`08:30-12:00, 13:30-18:00`), and `closed`. |
| `SPEC-HRS-002` | `OfficeHours.cpp` | `parseHours()` throws `UserError` on overlapping blocks, inverted ranges, unparseable tokens, or more than 6 blocks per day. |
| `SPEC-HRS-003` | `OfficeHours.cpp` | `hoursText()` and `shortHours()` render split hours and closed days consistently. |
| `SPEC-AVL-001` | `Schedule.cpp` | `Settings::on(day)` returns special-day overrides (including explicit empty holiday closure) in preference to regular weekday hours. |
| `SPEC-AVL-002` | `Schedule.cpp` | `withinHours()` returns `true` only when `[start, end)` falls completely within one continuous shift on a single day, rejecting break-spanning and cross-midnight intervals. |
| `SPEC-AVL-003` | `Availability.cpp` | `openSlots()` emits slot starts within office hours, excluding slots colliding with busy intervals, earlier than `now + minNoticeMinutes`, or beyond `horizonDays`. |
| `SPEC-AVL-004` | `Availability.cpp` | `openBlocks()` merges contiguous open slots into continuous intervals while preserving gaps. |
| `SPEC-REC-001` | `AppointmentBook.cpp` | `parseFrequency()` accepts `daily`, `weekly`, `biweekly`, `monthly`, and `N(d|w|m)` forms, and rejects zero counts or unknown units. |
| `SPEC-REC-002` | `AppointmentBook.cpp` | `step()` advances daily/weekly series exactly and advances monthly series by nth weekday, falling back to the last weekday of the month when no 5th occurrence exists. |
| `SPEC-ICS-001` | `StaffSchedule.cpp` | `clientNumber()` formats canonical `C<id>` identifiers, and `exportIcs()` generates standards-compliant `VCALENDAR`/`VEVENT` blocks with UTC timestamps. |

---

## 3. Terminal UI, Calendar Rendering, Text Editor & Theme (`tests/test_sdd_terminal_ui.cpp`)

| Spec ID | Component | Behavioral Contract & Invariants |
|---|---|---|
| `SPEC-TERM-001` | `TerminalScreen.cpp` | `decodeEvent()` decodes ASCII/lowercase keys, Enter, CSI arrow/navigation/F10 sequences, SGR mouse Press/Click/Wheel events (0-indexed coordinates), buffered vs. complete Escape, and UTF-8 text mode. |
| `SPEC-TERM-002` | `TerminalScreen.cpp` | `withoutCodes()`, `clip()`, `wrap()`, `wrapIndented()`, and `columns()` respect display widths, strip standard and 256-color SGR codes accurately, preserve indentation, and carry active ANSI colors across wrapped lines. |
| `SPEC-THEME-001` | `TerminalTheme.h` | Monochrome mode (`color=false`) never emits ANSI color codes; styled bars and rules match exact requested display width in both color and monochrome modes; focus highlight uses bright-teal accent in color mode and reverse video (`\033[7m`) in monochrome. |
| `SPEC-CAL-001` | `CalendarView.cpp` | `weekStart()`, `monthStart()`, `addMonths()` (including positive/negative year rollovers), and `monthGridEnd()` satisfy calendar boundary invariants. |
| `SPEC-CAL-002` | `CalendarView.cpp` | `dayView()`, `weekView()`, and `monthView()` enforce width/height limits, keep every `HotSpot` strictly inside rendered bounds, render shade glyphs (`░`, `▓`, `█`) and upgraded chrome (`│`, `╭`, `╰`), and emit zero ANSI escape codes when `style.color == false`. |
| `SPEC-EDIT-001` | `TextEditor.cpp` | `TextBuffer` handles insert, newline, backspace line-merge, delete, cursor navigation, word-wrap layout, and `resize()` reflow without mutating underlying text. |
| `SPEC-EDIT-002` | `TextEditor.cpp` | `turnPages()` clamps scrolling within page bounds and smoothly transitions forward to the top of the next page or backward to the bottom of the previous page. |

---

## 4. Security, Cryptography, Sealing & Rate Limiting (`tests/test_sdd_security.cpp`)

| Spec ID | Component | Behavioral Contract & Invariants |
|---|---|---|
| `SPEC-SEC-001` | `Crypto.cpp` | `randomToken()` produces unique 64-character lowercase hexadecimal tokens (256 bits of CSPRNG entropy). |
| `SPEC-SEC-002` | `Crypto.cpp` | `sha256Hex()` matches NIST FIPS 180-4 test vectors (`""`, `"abc"`). |
| `SPEC-SEC-003` | `Crypto.cpp` | `constantTimeEquals()` returns `true` only for identical byte sequences of equal length. |
| `SPEC-SEC-004` | `Crypto.cpp` | `hashPassword()` generates uniquely salted `scrypt-15-8-3` hashes verified by `verifyPassword()`, rejecting wrong passwords and malformed hash strings. |
| `SPEC-SEAL-001` | `Sealing.cpp` | `makeKeyPair()`, `seal()`, `PrivateKey::unlock()`, and `PrivateKey::open()` produce PEM certificates/encrypted keys, hide plaintext in CMS AES-256-GCM envelopes, reject wrong passphrases, and decrypt accurately with the right passphrase. |
| `SPEC-SEAL-002` | `Sealing.cpp` | `PrivateKey::open()` throws `std::runtime_error` when decrypting with a different key or when ciphertext has been tampered with. |
| `SPEC-RATE-001` | `Accounts.cpp` | `RateLimiter::allow()` enforces the configured per-address request ceiling while isolating independent client addresses. |
