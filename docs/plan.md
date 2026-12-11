# Development Plan for QuantaSerene

This document defines the engineering roadmap, architectural milestones, and release criteria for **QuantaSerene**—the native C++ appointment scheduling web server (`QuantaSerene`) and full-screen staff/administrator terminal suite (`QuantaSereneStaff`).

---

## Architecture & Design Principles

1. **Privacy by Link-Time Isolation:** The public web server (`QuantaSerene`) never links `StaffSchedule.cpp`, `AppointmentBook.cpp`, `Notes.cpp`, or `NotesStore.cpp`. Client directories, merged schedules, and clinical notes are architecturally unreachable over HTTP.
2. **Direct Database Accountability:** Staff and administrators connect to PostgreSQL using individual database roles (`my_schedules()`), and every view or mutation is written to an append-only activity log (`Activity.cpp`).
3. **Local-Only Encrypted Clinical Notes:** Administrator notes are sealed with standard CMS / AES-256-GCM (`Sealing.cpp`) and stored exclusively in a private local PostgreSQL instance (`NotesStore.cpp`) on the administrator's own machine, with automatic inactivity locking and disabled core dumps.
4. **Zero-Friction Terminal Experience:** Every workflow works seamlessly via full-screen mouse + keyboard UI (`StaffMenu`, `CalendarView`, `TextEditor`) as well as scriptable CLI commands, with monochrome (`NO_COLOR`) accessibility.

---

## Phase 1: Core Scheduling, Calendar Sync & Security Foundation (Completed)

- [x] **Scheduling Engine & Conflict Detection (`Schedule.cpp`, `Availability.cpp`, `OfficeHours.cpp`):**
  - Open-slot computation honoring weekday office hours, special/holiday overrides, appointment duration, minimum notice, and booking horizon.
  - Serialized transactional schedule locking (`lockSchedule`) to prevent double-booking races across HTTP requests, calendar syncs, and staff sessions.
  - Overlap detection for appointments, busy blocks, and competing requests, plus explicit staff overlap acceptance (`allowOverlap`).
- [x] **Staff Workflows & Recurrence (`StaffSchedule.cpp`, `AppointmentBook.cpp`):**
  - Client identity tracking (`C#` numbers), merge (`sameclient`), and split (`newclient`).
  - Recurring appointment series (`daily`, `weekly`, `biweekly`, `monthly` by nth weekday, `Nd`/`Nw`/`Nm`), series extension, and single vs. following moves/cancellations.
  - Appointment completion and follow-up booking workflows.
- [x] **Calendar Aggregation & Export (`CalendarParser.cpp`, `CalendarSync.cpp`, `FeedFetcher.cpp`):**
  - Multi-format parsing (iCalendar via `libical`, JSON, CSV) with recurring event expansion and safe truncation detection.
  - Periodic background polling and manual file import/export (`exportIcs`).
- [x] **Public Web Server & Automated Notifications (`WebServer.cpp`, `Accounts.cpp`, `Mailer.cpp`, `Crypto.cpp`):**
  - Public booking pages (`/:page`), tokenized status lookup (`/request/:token`), and conflict-only `/admin` panel.
  - Salted `scrypt` password hashing, CSRF tokens, `Origin` enforcement, strict CSP, and per-IP sliding-window rate limiting.
  - TLS-enforced SMTP delivery for confirmations, schedule changes, and 1-week / 1-day reminders with retry and unsent-email fallback for staff.
- [x] **Encrypted Local Administrator Notes (`Notes.cpp`, `NotesStore.cpp`, `Sealing.cpp`, `LocalPostgres.cpp`):**
  - Private local PostgreSQL lifecycle, CMS AES-256-GCM keypair & sealing, append-only General/Interventions sections, encrypted access log, and inactivity lock.
- [x] **Cross-Platform Abstraction (`Platform.h`, `PlatformPosix.cpp`, `PlatformWindows.cpp`):**
  - Unified terminal raw console, file locking, private directory/file permissions, process execution, and IANA time zones (POSIX TZ & Windows C++20 `<chrono>`).

---

## Phase 2: Terminal Interface Upgrade, SDD Verification & Operational Readiness (In Progress)

- [x] **Terminal UI Visual Upgrade (`TerminalTheme.h`, `TerminalScreen.cpp`, `CalendarView.cpp`, `StaffMenu.cpp`, `TextEditor.cpp`, `staff_main.cpp`, `Demo.cpp`):**
  - Unified Serene Slate & Teal ANSI theme with full `NO_COLOR` monochrome fallback.
  - Flicker-free synchronized frame rendering (DEC mode 2026 + per-line `\033[K` clearing).
  - Branded home dashboard with live status strip (`requests`, `conflicts`, `to finish`, or `✓ All clear`) and `[1]`–`[9]` keycap badges.
  - Rounded drop-down menus (`╭─╮│╰─╯`), styled action buttons (`[ ▸ Action ]`), semantic footer toast bars, crisp calendar timeline gutter (`│`/`┆`), and rounded month grids.
- [x] **Specification-Driven Development (SDD) Test Suites (`tests/sdd_framework.h`, `tests/test_sdd_*.cpp`, `docs/sdd-specifications.md`):**
  - Native C++ SDD harness tracing 37 formal specifications across Core, Scheduling, Terminal UI, and Security/Sealing suites.
  - Cross-platform `Makefile` targets (`make test-sdd`, `make clean`).
- [x] **Documentation Alignment (`README.md`, `docs/plan.md`, `docs/enhancements.md`, `docs/sdd-specifications.md`):**
  - Complete installation, configuration, backup, and usage documentation matching the current C++ architecture.
- [ ] **PostgreSQL Integration SDD Suite (`tests/test_sdd_database.cpp`):**
  - Ephemeral `initdb` test runner verifying `requestAppointment`, `confirmAppointment`, `moveSeries`, `cancelSeries`, `applyCalendar`, `NotesArchive`, and `Activity` logs end-to-end.
- [ ] **Calendar Parser & Sync SDD Suite (`tests/test_sdd_parser.cpp`):**
  - Specification tests covering iCalendar RRULE expansion, timezone conversions, malformed feed rejection, and CSV/JSON edge cases (linked with `libical`).
- [ ] **Automated CI Pipeline & Release Packaging:**
  - GitHub Actions matrix compiling and executing all SDD suites on Ubuntu, macOS, and Windows (MinGW-w64 / MSVC).
  - Sample `quantaserene.conf.example` and database schema bootstrap verification.

---

## Phase 3: Multi-Administrator Workflows & Client Experience (Planned)

- [ ] **Waitlist & Cancellation Backfill:**
  - Allow clients to opt into earlier-slot alerts when no preferred time is open; surface matching waitlisted clients to staff when an appointment is cancelled.
- [ ] **Buffer Times & Appointment Types:**
  - Support configurable pre-/post-appointment transition buffers (e.g., 10-minute note-writing buffer) and selectable visit types (intake 60m, follow-up 30m, telehealth vs. in-person).
- [ ] **Client Self-Service Actions via Status Link:**
  - Optional clinic-controlled ability for clients to cancel or request a reschedule from `/request/:token` within notice rules, generating an audited staff notification.
- [ ] **Calendar Attachment & Richer Email Templates:**
  - Attach standards-compliant `.ics` invites to confirmation and reschedule emails, plus customizable clinic header/footer wording in `quantaserene.conf`.
- [ ] **Two-Way Calendar Synchronization:**
  - Optional CalDAV / Google Calendar / Microsoft 365 push-back of confirmed appointments (with privacy-safe opaque summaries like `"Booked appointment"` so client names never leave QuantaSerene).

---

## Phase 4: Clinical Productivity, Compliance & Long-Term Governance (Planned)

- [ ] **Structured Note Templates & Quick Snippets:**
  - Optional SOAP / DAP / BIRP section templates inside `TextEditor`, still sealed with the same CMS AES-256-GCM envelope.
- [ ] **Verified Encrypted Backup & Restore CLI:**
  - `QuantaSerene backup` and `QuantaSereneStaff notes-backup` commands that create integrity-checked archives and verify decryption/restore readiness without exposing plaintext.
- [ ] **Audit Export & Retention Controls:**
  - Filtered CSV/JSON export of `activity` and `notes-log` records for compliance audits, plus configurable retention windows.
- [ ] **Theme & Accessibility Profiles:**
  - Configurable terminal palettes (`serene`, `high-contrast`, `mono`) in `quantaserene.conf` and screen-reader-friendly plain-line output mode.

---

## Release Readiness Checklist

Before cutting any tagged release:
1. All SDD suites (`make test-sdd`) pass with zero compiler warnings and zero failed specifications.
2. Full build (`make all`) succeeds on target POSIX and Windows environments.
3. Terminal UI manually verified in 80x24 mode, full-screen wide mode (`f`), color mode, and `NO_COLOR=1` monochrome mode.
4. `QuantaSereneStaff --demo` completes cleanly both interactively and when piped to non-TTY stdout.
5. `README.md` and `docs/sdd-specifications.md` match all CLI commands, configuration keys, and environment variables.
