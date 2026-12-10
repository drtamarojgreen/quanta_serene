#include "Mailer.h"

#include <curl/curl.h>
#include <openssl/evp.h>

#include <algorithm>
#include <cstring>
#include <ctime>
#include <iostream>
#include <memory>

#include "Crypto.h"
#include "Schedule.h"
#include "Text.h"

namespace {

std::string base64(const std::string& s) {
    std::string out(4 * ((s.size() + 2) / 3) + 1, '\0');
    int n = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(&out[0]), reinterpret_cast<const unsigned char*>(s.data()), static_cast<int>(s.size()));
    out.resize(n);
    return out;
}

/// A header value as RFC 2047 encoded words of at most 75 characters, which also makes
/// it impossible for a value to add headers of its own.
std::string headerText(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        size_t n = std::min<size_t>(42, s.size() - i);
        while (i + n < s.size() && (static_cast<unsigned char>(s[i + n]) & 0xC0) == 0x80) --n;
        out += (out.empty() ? "" : "\r\n ") + std::string("=?UTF-8?B?") + base64(s.substr(i, n)) + "?=";
        i += n;
    }
    return out;
}

struct Upload { const std::string& data; size_t sent = 0; };

size_t provide(char* buffer, size_t size, size_t count, void* source) {
    auto* u = static_cast<Upload*>(source);
    size_t n = std::min(size * count, u->data.size() - u->sent);
    std::memcpy(buffer, u->data.data() + u->sent, n);
    u->sent += n;
    return n;
}

}  // namespace

void checkMailConfig(const MailConfig& c) {
    if (c.url.empty()) return;
    if (c.url.compare(0, 7, "smtp://") != 0 && c.url.compare(0, 8, "smtps://") != 0) {
        throw std::runtime_error("SMTP_URL must start with smtp:// or smtps://.");
    }
    if (!validEmail(c.from)) throw std::runtime_error("Set MAIL_FROM to the address that confirmations are sent from.");
}

void sendEmail(const MailConfig& c, const std::string& to, const std::string& subject, const std::string& text) {
    if (!validEmail(to)) throw std::runtime_error("The email address is not valid.");
    std::string message = "Date: " + mailDate(nowInstant()) + "\r\nFrom: " + headerText(c.fromName) + " <" + c.from + ">\r\nTo: <" + to +
                          ">\r\nSubject: " + headerText(subject) + "\r\nMessage-ID: <" + randomToken() + c.from.substr(c.from.find('@')) +
                          ">\r\nAuto-Submitted: auto-generated\r\nMIME-Version: 1.0\r\nContent-Type: text/plain; charset=utf-8\r\n"
                          "Content-Transfer-Encoding: base64\r\n\r\n";
    std::string body = base64(text);
    for (size_t i = 0; i < body.size(); i += 76) message += body.substr(i, 76) + "\r\n";

    std::unique_ptr<CURL, void (*)(CURL*)> curl(curl_easy_init(), curl_easy_cleanup);
    if (!curl) throw std::runtime_error("The mail client could not be started.");
    std::unique_ptr<curl_slist, void (*)(curl_slist*)> recipients(curl_slist_append(nullptr, ("<" + to + ">").c_str()), curl_slist_free_all);
    Upload upload{message};
    CURL* h = curl.get();
    std::string from = "<" + c.from + ">";
    curl_easy_setopt(h, CURLOPT_URL, c.url.c_str());
    curl_easy_setopt(h, CURLOPT_PROTOCOLS_STR, "smtp,smtps");
    curl_easy_setopt(h, CURLOPT_USE_SSL, static_cast<long>(c.user.empty() ? CURLUSESSL_TRY : CURLUSESSL_ALL));
    if (!c.user.empty()) {
        curl_easy_setopt(h, CURLOPT_USERNAME, c.user.c_str());
        curl_easy_setopt(h, CURLOPT_PASSWORD, c.password.c_str());
    }
    curl_easy_setopt(h, CURLOPT_MAIL_FROM, from.c_str());
    curl_easy_setopt(h, CURLOPT_MAIL_RCPT, recipients.get());
    curl_easy_setopt(h, CURLOPT_UPLOAD, 1L);
    curl_easy_setopt(h, CURLOPT_READFUNCTION, provide);
    curl_easy_setopt(h, CURLOPT_READDATA, &upload);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(h, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    CURLcode result = curl_easy_perform(h);
    if (result != CURLE_OK) {
        long code = 0;
        curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
        throw std::runtime_error(std::string(curl_easy_strerror(result)) + (code ? " (mail server code " + std::to_string(code) + ")" : ""));
    }
}

void sendClientEmails(Database& db, const std::string& businessName, const MailSender& send) {
    const int kAttempts = 5;
    // Reminders that have come due. A week's reminder gives way to the day's; one that was
    // due before the client was told the time is skipped; a moved appointment gets new ones.
    db.query(R"(
        INSERT INTO client_emails AS m (entry_id, slot, kind, for_start)
        SELECT e.id, r.slot, 'reminder', e.starts_at
        FROM schedule_entries e
        CROSS JOIN (VALUES ('week', interval '7 days', interval '1 day'), ('day', interval '1 day', interval '0')) AS r (slot, ahead, until)
        WHERE e.kind = 'appointment' AND e.status = 'confirmed' AND e.client_email <> ''
          AND e.starts_at BETWEEN now() AND now() + interval '7 days'
          AND now() >= e.starts_at - r.ahead AND now() < e.starts_at - r.until AND e.settled_at < e.starts_at - r.ahead
        ON CONFLICT (entry_id, slot) DO UPDATE SET for_start = excluded.for_start, state = 'queued', attempts = 0,
            next_attempt_at = now(), revision = m.revision + 1 WHERE m.for_start <> excluded.for_start)");
    // Cancelled, over or out of date before the email went out: nothing left to say.
    db.query(R"(
        DELETE FROM client_emails m USING schedule_entries e WHERE e.id = m.entry_id AND m.state = 'queued'
          AND (e.status NOT IN ('pending', 'confirmed') OR e.ends_at <= now()
               OR (m.kind = 'reminder' AND (e.status <> 'confirmed' OR m.for_start <> e.starts_at OR e.starts_at <= now()
                                            OR (m.slot = 'week' AND e.starts_at <= now() + interval '1 day')))))");
    Result due = db.query(R"(
        SELECT e.id, a.name AS administrator, client_email, status, slot, m.kind, revision, attempts,
               extract(epoch FROM starts_at)::bigint AS s, extract(epoch FROM ends_at)::bigint AS e
        FROM client_emails m JOIN schedule_entries e ON e.id = m.entry_id JOIN administrators a ON a.id = e.administrator_id
        WHERE state = 'queued' AND next_attempt_at <= now() ORDER BY next_attempt_at, starts_at LIMIT 20)");
    for (int i = 0; i < due.rows(); ++i) {
        int id = due.integer(i, "id"), attempt = due.integer(i, "attempts") + 1;
        Instant start = due.integer(i, "s");
        std::string to = due.text(i, "client_email"), kind = due.text(i, "kind"), subject, text, what, error;
        const std::string with = " with " + due.text(i, "administrator") + " at " + businessName;
        bool pending = due.text(i, "status") == "pending";
        if (pending) {
            what = "the new time";
            subject = "New time for your request: ";
            text = "We have changed the time of your appointment request" + with + " to:";
        } else if (kind == "reminder") {
            what = due.text(i, "slot") == "week" ? "the 1-week reminder" : "the 1-day reminder";
            subject = "Reminder of your appointment: ";
            text = "This is a reminder of your appointment" + with + ":";
        } else if (kind == "moved") {
            what = "the move";
            subject = "Appointment moved: ";
            text = "Your appointment" + with + " has been moved. The new time is:";
        } else {
            what = "the confirmation";
            subject = "Appointment confirmed: ";
            text = "Your appointment" + with + " is confirmed:";
        }
        subject += formatDateTime(start);
        text += "\n\n" + formatLongDate(localDate(start)) + "\n" + formatRange(start, due.integer(i, "e")) + " " + zoneAbbreviation(start) +
                "\nReference #" + std::to_string(id) + "\n" + (pending ? "\nIt is not confirmed yet. We will contact you when it is.\n" : "") +
                "\nIf this does not suit you, please contact us.\n";
        try {
            send(to, subject, text);
        } catch (const std::exception& e) {
            error = oneLine(e.what(), 300);
            std::cerr << "Emailing the client of #" << id << ": " << error << std::endl;
        }
        Database::Transaction tx(db);
        const char* state = error.empty() ? "sent" : attempt >= kAttempts ? "failed" : "queued";
        // If staff changed the appointment meanwhile, the row stays queued for the new state.
        tx.query("UPDATE client_emails SET state = $2, attempts = $3, next_attempt_at = now() + make_interval(mins => $4::int) "
                 "WHERE entry_id = $1 AND revision = $5 AND slot = $6", {id, state, attempt, attempt * attempt * 2, due.text(i, "revision"), due.text(i, "slot")});
        if (error.empty()) addHistory(tx, id, "Server", "Emailed " + what + " to " + to);
        else if (attempt >= kAttempts) addHistory(tx, id, "Server", "Could not email " + what + ": " + error + ". Contact the client.");
        tx.commit();
    }
}
