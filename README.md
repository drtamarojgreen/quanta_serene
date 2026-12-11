# QuantaSerene

QuantaSerene is a native C++ appointment scheduling, calendar aggregation, and encrypted clinical-notes suite built for practices and multi-administrator teams. It prioritizes privacy by construction: public booking and conflict resolution run in a minimal web server, while staff work in a full-screen interactive terminal application connected directly to PostgreSQL—and administrator session notes remain strictly encrypted on the administrator's own machine.

---

## Architecture Overview

QuantaSerene is delivered as two cleanly separated native executables:

| Executable | Role | Data Boundary |
|---|---|---|
| **`QuantaSerene`** | Public booking web server, `/admin` conflict panel, periodic online calendar feed synchronizer (iCalendar, JSON, CSV), SMTP email notifier, and local PostgreSQL setup CLI. | Never links `StaffSchedule`, `AppointmentBook`, or `Notes`. Cannot serve client directories, merged schedules, or clinical notes. |
| **`QuantaSereneStaff`** | Full-screen interactive terminal interface (mouse + keyboard) and scriptable CLI for staff and administrators, including built-in `--demo` tour and local encrypted notes. | Connects directly to PostgreSQL under the staff member's or administrator's own database role (`my_schedules()`). |

---

## Key Features

### Public Booking & Conflict Web Server (`QuantaSerene`)
- **Per-Administrator Booking Pages (`/:page`):** Clients view real-time open slots (filtered by office hours, special/holiday hours, appointment length, minimum notice, and booking horizon) and submit appointment requests with optional alternate times.
- **Secret Status Links (`/request/:token`):** Clients check confirmation or reschedule status using a 256-bit random token (stored hashed with SHA-256).
- **Scoped Conflict Panel (`/admin`):** Hardened sign-in (salted `scrypt` passwords, sliding-window rate limiting, `Origin` verification, CSRF tokens, strict CSP headers) showing unresolved overlaps only—no client list or merged schedule.
- **Calendar Sync & SMTP Notifications:** Polls external `https://`, `http://`, or `webcal://` feeds (iCalendar, JSON, CSV) on a configurable interval and sends confirmation, move, and 1-week / 1-day reminder emails over TLS-required SMTP.

### Upgraded Terminal Interface (`QuantaSereneStaff`)
- **Modern Serene Slate & Teal Theme:** Cohesive ANSI palette (`TerminalTheme.h`) that adapts to both dark and light terminal themes, respects `NO_COLOR`, and falls back cleanly to bold/underline/reverse video on monochrome terminals.
- **Flicker-Free Full-Screen Rendering:** Synchronized terminal updates (DEC mode 2026) and per-line clearing eliminate redraw flicker across menus, lists, calendars, and the split-pane note editor.
- **Branded Dashboard & Live Status Strip:** The home screen surfaces pending requests, unresolved conflicts, and appointments awaiting completion at a glance, paired with `[1]`–`[9]` keycap badges and full mouse + keyboard navigation.
- **Drop-Down Menus & Action Controls:** Rounded-border drop-down menus (`╭─╮│╰─╯`) accessible via mouse click, `F10`, or underlined shortcut keys, plus `[ ▸ Action ]` choice controls and a right-aligned scroll/toast status bar.
- **Day, Week & Month Visual Calendars:**
  - Crisp timeline gutter (`│` / `┆`) and rounded month grid borders with shaded time blocks that remain readable even without color: `░` open, `▒` requested, `▓` confirmed, `█` conflict, `/` busy, `=` completed.
  - Full-window toggle (`f` or `[Full screen]`), clickable appointments/open stretches, and instant switching (`d`, `w`, `m`, `t`, `g`, `h`).
- **Complete Scheduling Workflows:**
  - Client directory with canonical `C#` client numbers (`clients`, `client C7`, `sameclient`, `newclient`).
  - Request triage (`pending`, `confirm`, `decline`), booking (`new`), moving (`move`), cancellation (`cancel`), completion (`complete`), and follow-ups (`followup ID 2w`).
  - Recurring series (`repeat`, `extend`, `series`, `move ... following`, `cancel ... following`).
  - Office hours editor with visual bar chart (`hours`) and booking rules (`rules length|notice|horizon`).
  - Multi-administrator switching (`schedule NAME` or `--for NAME`) and administrator activity audit log (`activity`).
- **Built-In Interactive Tour:** Run `QuantaSereneStaff --demo` with no database required to walk through both staff and administrator workflows.

### Encrypted Local Administrator Notes
- Stored strictly on the administrator's own machine inside a private, local-only PostgreSQL instance (`~/.quanta/serene` by default), never transmitted to the scheduling server.
- Sealed with standard **CMS / AES-256-GCM** public-key encryption (`Sealing.h`), so notes can be appended and verified using `openssl cms -decrypt` if needed, while reading requires unlocking the passphrase-protected private key.
- Append-only notes (General and Interventions sections), encrypted access log (`notes-log`), automatic inactivity lock (`NOTES_LOCK_SECONDS`, default 3600s), core dumps disabled (`platform::forbidCoreDumps()`), and side-by-side reference notes while writing (`TextEditor`).

---

## Prerequisites

- **C++ Compiler:** C++20 (`g++` 11+ or `clang++` 14+) — C++20 `<chrono>` time zones are used on Windows for IANA time zone resolution; C++17+ works on POSIX.
- **Build Tool:** `make` (or `mingw32-make` on Windows).
- **Libraries:**
  - PostgreSQL client library (`libpq` / `libpq-fe.h`) and PostgreSQL server binaries (`initdb`, `pg_ctl`, `postgres`) for local database creation and encrypted notes.
  - OpenSSL (`libcrypto`, `libssl`).
  - `libcurl` (for online calendar fetching and SMTP email delivery).
  - `libical` (for iCalendar `.ics` parsing).
  - `httplib.h` (cpp-httplib header for `WebServer.cpp`).

---

## Building

```bash
# Build both QuantaSerene (web server) and QuantaSereneStaff (terminal app)
make

# Build and run all Specification-Driven Development (SDD) test suites
make test

# Remove compiled binaries and build artifacts
make clean
```

On Windows with MinGW-w64 and PostgreSQL installed in `C:/Program Files/PostgreSQL/18`:

```powershell
$env:PATH = "C:\Program Files\PostgreSQL\18\bin;" + $env:PATH
mingw32-make test-sdd
```

---

## Quick Start

### 1. Try the Interactive Tutorial (No Database Needed)
```bash
./QuantaSereneStaff --demo
```

### 2. Initialize the Scheduling Database & Accounts
```bash
# Create and start a local scheduling database (default ~/.quanta/serene, port 5433)
./QuantaSerene create-database

# Add an administrator (account, display name, public booking page slug)
./QuantaSerene add-administrator dana "Dana Reyes" dana-reyes

# Optionally add staff who can work across all administrators' schedules
./QuantaSerene add-staff maria

# Optionally create a web /admin conflict-panel login for an administrator
./QuantaSerene create-admin dana-web dana
```

### 3. Start the Web Server
```bash
BUSINESS_TZ=America/New_York BUSINESS_NAME="Greenhouse Mental Health" ./QuantaSerene serve
```

### 4. Launch the Staff Terminal Application
```bash
# Opens the full-screen interactive menu
DATABASE_URL="postgresql://dana:PASSWORD@localhost:5433/schedule" ./QuantaSereneStaff

# Or run a single command directly
./QuantaSereneStaff week
./QuantaSereneStaff --for dana pending
./QuantaSereneStaff list tomorrow 7
```

---

## Configuration

### Configuration File (`quantaserene.conf`)
Searched in order:
1. Path in `QUANTASERENE_CONFIG`
2. `~/.quanta/quantaserene.conf`
3. Next to the executable (`quantaserene.conf`)
4. `/etc/quantaserene.conf` (POSIX) or `C:\ProgramData\QuantaSerene\quantaserene.conf` (Windows)

Supported settings:

| Setting | Default | Description |
|---|---|---|
| `day_start` / `day_end` | `07:00` / `21:00` | Minimum full-hour range displayed in day/week calendars. |
| `office_start` / `office_end` | `07:00` / `17:00` | Default weekday office hours for newly added administrators. |
| `date_format` | `us` | Preset date/time style: `us`, `european`, or `iso`. |
| `date_short`, `date_medium`, `date_long`, `date_numeric` | Preset values | Custom display patterns (`YYYY`, `MMMM`/`MMM`/`MM`/`M`, `DD`/`D`, `dddd`/`ddd`). |
| `time_format` | `12` | Clock display format: `12` or `24`. |
| `administrators` | `several` | Set to `one` to enforce single-administrator mode, or `several`. |
| `database_path` | `~/.quanta/serene` | Absolute or `~`-prefixed directory for local database and notes storage. |
| `database_port` | `5433` | Port for the local scheduling PostgreSQL instance (`1`–`65535`). |
| `database_url` | *(empty)* | Default PostgreSQL connection URL (overridden by `DATABASE_URL`). |

### Environment Variables

| Variable | Component | Purpose |
|---|---|---|
| `DATABASE_URL` | Both | PostgreSQL connection URI (`postgresql://user:pass@host:port/db`). |
| `BUSINESS_TZ` | Server | IANA time zone (e.g., `America/New_York`); persisted to `settings` for staff clients. |
| `BUSINESS_NAME` | Server | Display name for booking pages and outgoing emails. |
| `HOST` / `PORT` | Server | Listen address (`127.0.0.1`) and port (`8080`). |
| `SYNC_INTERVAL_SECONDS` | Server | Online calendar polling interval (`30`–`86400`, default `7200`). |
| `ALLOW_PRIVATE_FEEDS` | Server | Set to `1` to allow calendar feed URLs on private/loopback networks. |
| `COOKIE_SECURE` | Server | Set to `0` only for local non-HTTPS development (default `1`). |
| `TRUSTED_PROXIES` | Server | Comma-separated proxy IPs trusted for `X-Forwarded-For`. |
| `SMTP_URL`, `SMTP_USER`, `SMTP_PASSWORD`, `MAIL_FROM` | Server | Outgoing SMTP configuration (`smtp://...` with STARTTLS or `smtps://...`). |
| `NOTES_LOCK_SECONDS` | Staff | Inactivity auto-lock timeout for unlocked notes (`1`–`3600`, default `3600`). |
| `NO_COLOR` | Staff | Disables ANSI color codes while preserving structural formatting and shading. |

---

## Backups

QuantaSerene intentionally keeps two separate data stores that must both be backed up:

1. **Scheduling Database:** Back up the PostgreSQL scheduling database using `pg_dump` (or snapshots of the `database_path` directory after running `QuantaSerene stop-database`).
2. **Administrator Encrypted Notes:** Notes exist **only** on the administrator's own machine inside `database_path` (default `~/.quanta/serene`). Back up this entire directory—including both the encrypted PostgreSQL data and the PEM key pair—to encrypted offline or off-site storage.
   - **Passphrase Recovery Warning:** If the notes passphrase is lost, the private key cannot be unlocked and the notes cannot be recovered.
   - **Independent Decryption:** Because notes use standard CMS (`AES-256-GCM`), archived ciphertexts can also be decrypted independently with `openssl cms -decrypt` given the encrypted private key and passphrase.

---

## Testing (SDD Test Suites)

QuantaSerene uses **Specification-Driven Development (SDD)** test suites built on a zero-dependency native C++ harness ([`tests/sdd_framework.h`](tests/sdd_framework.h)). Every test maps directly to a formal specification ID in [`docs/sdd-specifications.md`](docs/sdd-specifications.md):

| Suite | File | Specifications Covered |
|---|---|---|
| **Core** | [`tests/test_sdd_core.cpp`](tests/test_sdd_core.cpp) | `SPEC-TXT-001..005`, `SPEC-JSON-001..003`, `SPEC-TIME-001..003`, `SPEC-CFG-001..002` |
| **Scheduling** | [`tests/test_sdd_scheduling.cpp`](tests/test_sdd_scheduling.cpp) | `SPEC-HRS-001..003`, `SPEC-AVL-001..004`, `SPEC-REC-001..002`, `SPEC-ICS-001` |
| **Terminal UI** | [`tests/test_sdd_terminal_ui.cpp`](tests/test_sdd_terminal_ui.cpp) | `SPEC-TERM-001..002`, `SPEC-THEME-001`, `SPEC-CAL-001..002`, `SPEC-EDIT-001..002` |
| **Security** | [`tests/test_sdd_security.cpp`](tests/test_sdd_security.cpp) | `SPEC-SEC-001..004`, `SPEC-SEAL-001..002`, `SPEC-RATE-001` |

Run all suites with:

```bash
make test-sdd
```

---

## Documentation

- **[Development Plan (`docs/plan.md`)](docs/plan.md):** Phased engineering roadmap, architecture milestones, and release readiness criteria.
- **[Future Enhancements (`docs/enhancements.md`)](docs/enhancements.md):** Prioritized proposals for terminal UX, scheduling intelligence, client communications, compliance, and operations.
- **[SDD Specifications (`docs/sdd-specifications.md`)](docs/sdd-specifications.md):** Formal behavioral specifications, invariants, and test traceability matrix.

---

## License

Licensed under the MIT License. See [`LICENSE`](LICENSE) for details.
