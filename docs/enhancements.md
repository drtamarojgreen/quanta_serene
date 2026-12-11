# Future Enhancements for QuantaSerene

This document captures prioritized architectural proposals and product enhancements beyond the current development plan. Each item is evaluated against QuantaSerene's core principles: **link-time privacy isolation, local-only encrypted clinical notes, native C++ performance, and clean terminal ergonomics**.

---

## Priority Overview Matrix

| Category | Enhancement | Impact | Effort | Target Horizon |
|---|---|---|---|---|
| **Terminal UX** | Configurable themes & high-contrast palettes in `quantaserene.conf` | High | Low | Near-term |
| **Terminal UX** | Split-pane calendar + appointment detail drawer on wide terminals | High | Medium | Near-term |
| **Terminal UX** | Live incremental client & appointment search (`/`) | Medium | Medium | Near-term |
| **Scheduling** | Configurable buffer times & multiple appointment types | High | Medium | Mid-term |
| **Scheduling** | Smart conflict resolution suggestions (next open slots) | High | Medium | Mid-term |
| **Scheduling** | Waitlist management & cancellation backfill alerts | High | High | Mid-term |
| **Client Comms** | `.ics` calendar attachments in confirmation/move emails | High | Low | Near-term |
| **Client Comms** | Optional SMS reminders (Twilio / local gateway adapter) | High | Medium | Mid-term |
| **Client Comms** | Tokenized self-cancel / reschedule requests | Medium | Medium | Mid-term |
| **Security & Notes** | OS keychain / hardware key (FIDO2 / PKCS#11) unlock support | High | High | Long-term |
| **Security & Notes** | Automated encrypted backup & restore verification CLI | High | Medium | Near-term |
| **Security & Notes** | Structured clinical note templates (SOAP / DAP / BIRP) | Medium | Low | Mid-term |
| **Operations & QA** | Ephemeral PostgreSQL integration SDD suite & CI matrix | High | Medium | Near-term |
| **Operations & QA** | Health/readiness endpoint (`/healthz`) & structured JSON logs | Medium | Low | Near-term |

---

## 1. Terminal Interface & Accessibility Enhancements

### Configurable Terminal Themes (`theme = serene | high-contrast | mono`)
- **Concept:** Extend `Config` (`quantaserene.conf`) with a `theme` setting selecting between the default Serene Slate & Teal palette, a WCAG-inspired High-Contrast palette, a Warm Earth palette, or forced Monochrome (`mono`).
- **Benefits:** Improves legibility for staff with varying visual preferences and light/dark terminal emulators without altering `NO_COLOR` compliance.

### Responsive Split-Pane Calendar & Detail Drawer
- **Concept:** On wide terminals (`width >= 130` in full-screen mode), display the day/week calendar on the left and a live preview pane of the currently focused appointment or open slot on the right—mirroring the side-by-side layout already proven in `TextEditor`.
- **Benefits:** Eliminates context switching when triaging requests or inspecting overlapping conflicts.

### Incremental Search & Command Palette
- **Concept:** Upgrade `/` search in `Clients` (and add a global `Ctrl-K` quick-jump palette) to filter clients, `#ID` entries, and menu commands live as the user types, rather than pausing to a separate prompt screen.
- **Benefits:** Faster phone-side lookups during busy reception hours.

---

## 2. Scheduling Intelligence & Multi-Provider Workflows

### Appointment Types & Transition Buffers
- **Concept:** Support per-administrator appointment profiles (e.g., `Initial Intake — 60 min`, `Follow-Up — 30 min`, `Telehealth — 45 min`) plus optional before/after buffer minutes excluded from `openSlots()` for documentation and room turnover.
- **Benefits:** Reflects real clinical workflows where not every session shares a single fixed duration.

### Guided Conflict Resolution
- **Concept:** On the Conflicts page and `/admin` conflict panel, automatically compute and present the nearest open slots on the same day or week so staff can resolve overlaps with a single keypress or click.
- **Benefits:** Cuts conflict-resolution time from multiple lookups to one action while keeping full human oversight.

### Waitlist & Cancellation Backfill
- **Concept:** Allow clients to join a date/time-window waitlist when an administrator is fully booked. When `cancel` or `move` frees a slot, surface ranked waitlisted clients to staff with one-click booking and notification.
- **Benefits:** Reduces unrecovered empty slots caused by late cancellations.

### Privacy-Preserving Two-Way Calendar Sync
- **Concept:** Support outbound CalDAV or feed publishing that exports only opaque `"Busy"` time blocks (zero client names, notes, or contact details) to external calendars.
- **Benefits:** Keeps clinicians' personal/external calendars up to date without violating QuantaSerene's strict privacy model.

---

## 3. Client Communications & Public Booking Portal

### iCalendar (`.ics`) Email Attachments
- **Concept:** Attach a single-event `.ics` payload (reusing `exportIcs`) to confirmation and reschedule emails sent by `Mailer.cpp`, including `METHOD:REQUEST` / `METHOD:CANCEL`.
- **Benefits:** Clients can add or update appointments in Apple Calendar, Google Calendar, or Outlook in one click.

### Multi-Channel Reminders (SMS + Email)
- **Concept:** Introduce a pluggable notification transport interface alongside `Mailer.cpp` so clinics can optionally deliver 1-day reminders via an SMS gateway while preserving the existing retry-and-staff-fallback guarantee (`unsentEmails` / `told`).
- **Benefits:** Significantly reduces missed appointments for clients who rely on mobile text messages over email.

### Customizable Booking Portal Copy & Intake Prompts
- **Concept:** Allow administrators to configure clinic instructions, cancellation policies, and optional pre-visit questions displayed on `/:page`, while retaining strict CSP and zero third-party scripts.
- **Benefits:** Better client preparation without sacrificing web security or lightweight HTML rendering.

---

## 4. Encrypted Notes & Clinical Compliance

### Encrypted Backup & Verification Commands
- **Concept:** Add `QuantaSereneStaff notes-backup DEST` and `QuantaSereneStaff notes-verify ARCHIVE` to produce timestamped, checksum-verified backups of `~/.quanta/serene` and test-verify archive integrity.
- **Benefits:** Directly operationalizes the backup responsibility for local-only notes and prevents silent backup corruption.

### Structured Clinical Note Templates
- **Concept:** Allow administrators to seed a new `TextEditor` buffer from local templates (e.g., SOAP: Subjective / Objective / Assessment / Plan; DAP: Data / Assessment / Plan) stored inside the local `~/.quanta/serene` directory.
- **Benefits:** Speeds up consistent clinical documentation without sending template metadata to the central server.

### Hardware-Backed Key Unlock (FIDO2 / Smartcard / OS Keychain)
- **Concept:** Offer optional integration with hardware security keys or OS-protected keystores to unlock the CMS private key alongside passphrase authentication, while retaining standard PEM/CMS portability for disaster recovery.
- **Benefits:** Strengthens endpoint security and ergonomics during back-to-back sessions.

---

## 5. Operations, Testing & Deployment

### Ephemeral PostgreSQL Integration SDD Suite
- **Concept:** Expand the SDD test runner with an integration suite that spins up an isolated temporary `LocalPostgres` instance, loads the schema, and verifies transactional concurrency, `my_schedules()` role isolation, `NotesArchive` append-only invariants, and HTTP routes end-to-end.
- **Benefits:** Extends specification traceability from pure domain logic to full database and HTTP boundaries.

### Observability & Service Packaging
- **Concept:** Add a lightweight `/healthz` endpoint (checking DB reachability without leaking state), structured log output options for systemd/Windows Event Log, and ready-to-use `systemd` unit files and Windows Service wrappers.
- **Benefits:** Simplifies reliable unattended deployment in small-clinic environments.
