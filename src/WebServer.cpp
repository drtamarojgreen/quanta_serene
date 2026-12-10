#include "WebServer.h"

#define CPPHTTPLIB_FORM_URL_ENCODED_PAYLOAD_MAX_LENGTH 65536
#include "httplib.h"

#include <iostream>
#include <set>

#include "Accounts.h"
#include "Activity.h"
#include "Availability.h"
#include "Crypto.h"
#include "Schedule.h"
#include "Text.h"

extern const char kStyleCss[];

using httplib::Request;
using httplib::Response;

namespace {

const std::string kCookie = "qs_session";

std::string h(const std::string& s) { return escapeHtml(s); }

std::string cookie(const Request& req) {
    std::string all = "; " + req.get_header_value("Cookie"), key = "; " + kCookie + "=";
    size_t at = all.find(key);
    if (at == std::string::npos) return "";
    at += key.size();
    return all.substr(at, all.find(';', at) - at);
}

std::string input(const std::string& label, const std::string& hint, const std::string& attributes, const std::string& value) {
    return "<label>" + label + (hint.empty() ? "" : "<small>" + hint + "</small>") + "<input " + attributes + " value=\"" + h(value) + "\"></label>";
}

std::string errorBox(const std::string& message) {
    return message.empty() ? "" : "<p class=\"error\" role=\"alert\">" + h(message) + "</p>";
}

std::optional<long long> wholeNumber(const std::string& s) {
    if (s.empty() || s.size() > 12 || s.find_first_not_of("0123456789") != std::string::npos) return std::nullopt;
    return std::stoll(s);
}

}  // namespace

struct WebServer::Impl {
    Database& db;
    WebConfig config;
    httplib::Server server;
    RateLimiter loginLimit{10, 15 * 60};
    RateLimiter requestLimit{10, 60 * 60};

    Impl(Database& db, const WebConfig& config) : db(db), config(config) {
        server.set_payload_max_length(65536);
        if (!config.trustedProxies.empty()) server.set_trusted_proxies(config.trustedProxies);
        server.set_default_headers({
            {"Content-Security-Policy", "default-src 'none'; style-src 'self'; form-action 'self'; base-uri 'none'; frame-ancestors 'none'"},
            {"X-Content-Type-Options", "nosniff"},
            {"Referrer-Policy", "same-origin"},
        });
        server.set_exception_handler([this](const Request& req, Response& res, std::exception_ptr ep) {
            try {
                std::rethrow_exception(ep);
            } catch (const std::exception& e) {
                std::cerr << req.method << " " << req.path << ": " << e.what() << std::endl;
            } catch (...) {
            }
            message(res, 500, "Something went wrong", "Nothing was changed. Please try again in a moment.");
        });
        server.set_error_handler([this](const Request&, Response& res) {
            if (!res.body.empty()) return httplib::Server::HandlerResponse::Unhandled;
            int status = res.status;
            if (status == 404) message(res, 404, "Page not found", "Check the address, or start from the list of open times.");
            else message(res, status, "That did not work", "The request could not be processed.");
            return httplib::Server::HandlerResponse::Handled;
        });
        server.set_pre_routing_handler([this](const Request& req, Response& res) {
            // Browsers send Origin with every form post; another site's is refused.
            std::string origin = req.get_header_value("Origin"), host = req.get_header_value("Host");
            if (req.method == "POST" && !origin.empty() && origin != "https://" + host && origin != "http://" + host) {
                message(res, 403, "Request refused", "The form was sent from another site.");
                return httplib::Server::HandlerResponse::Handled;
            }
            return httplib::Server::HandlerResponse::Unhandled;
        });
        adminRoutes();
        publicRoutes();  // has the address that takes any word, so it comes last
    }

    // ------------------------------------------------------------------ pages

    void page(Response& res, const std::string& title, const std::string& body, const std::string& side = "", bool narrow = false) {
        res.set_header("Cache-Control", "no-store");
        res.set_content("<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\">"
                        "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\"><title>" + h(title) + " · " +
                        h(config.businessName) + "</title><link rel=\"stylesheet\" href=\"/style.css\"></head><body><header>"
                        "<a class=\"name\" href=\"/\">" + h(config.businessName) + "</a>" + side + "</header><main" +
                        (narrow ? " class=\"narrow\"" : "") + "><h1>" + h(title) + "</h1>" + body + "</main></body></html>",
                        "text/html; charset=utf-8");
    }

    void message(Response& res, int status, const std::string& title, const std::string& text, const std::string& back = "/") {
        res.status = status;
        page(res, title, "<p>" + h(text) + "</p><p><a href=\"" + back + "\">See open times</a></p>", "", true);
    }

    void publicRoutes() {
        server.Get("/style.css", [](const Request&, Response& res) {
            res.set_header("Cache-Control", "max-age=300");
            res.set_content(kStyleCss, "text/css; charset=utf-8");
        });
        server.Get("/", [this](const Request&, Response& res) { frontPage(res); });
        server.Get("/request/:token", [this](const Request& req, Response& res) { statusPage(req, res); });
        // Last, because any other word is the address of an administrator's booking page.
        server.Get("/:page", [this](const Request& req, Response& res) {
            if (auto who = administratorFor(req, res)) availabilityPage(*who, req, res);
        });
        server.Get("/:page/book", [this](const Request& req, Response& res) {
            auto who = administratorFor(req, res);
            if (!who) return;
            AppointmentRequest q;
            q.start = wholeNumber(req.get_param_value("start")).value_or(0);
            bookingPage(*who, res, q, {}, "");
        });
        server.Post("/:page/book", [this](const Request& req, Response& res) {
            if (auto who = administratorFor(req, res)) book(*who, req, res);
        });
    }

    /// Whose booking page it is: their schedule, and how clients know them.
    struct Who { Database db; std::string name, path; };

    std::optional<Who> administratorFor(const Request& req, Response& res) {
        Result r = db.query("SELECT id, name, page FROM administrators WHERE page = $1", {req.path_params.at("page")});
        if (r.rows()) return Who{db.on(r.integer(0, "id")), r.text(0, "name"), "/" + r.text(0, "page")};
        message(res, 404, "Page not found", "Check the address.");
        return std::nullopt;
    }

    void frontPage(Response& res) {
        Result r = db.query("SELECT name, page FROM administrators ORDER BY name");
        if (r.rows() == 1) return res.set_redirect("/" + r.text(0, "page"), 302);
        if (r.rows() == 0) return message(res, 503, "Not open yet", "Booking has not been set up.");
        std::string body = "<p>With whom would you like an appointment?</p><ul class=\"people\">";
        for (int i = 0; i < r.rows(); ++i) body += "<li><a href=\"/" + h(r.text(i, "page")) + "\">" + h(r.text(i, "name")) + "</a></li>";
        page(res, "Book an appointment", body + "</ul>", "", true);
    }

    void availabilityPage(Who& who, const Request& req, Response& res) {
        Database& db = who.db;
        Settings s = loadSettings(db);
        Date today = localDate(nowInstant()), last = addDays(today, s.horizonDays);
        Date first = parseDate(req.get_param_value("from")).value_or(today);
        if (first < today) first = today;
        if (last < first) first = last;
        auto days = loadAvailability(db, s, first, 7);

        std::string body = "<p class=\"muted\">Appointments last " + std::to_string(s.appointmentMinutes) +
                           " minutes. Choose a time and we will confirm it by phone or email. Times are " +
                           h(zoneAbbreviation(localInstant(first, 720))) + ".</p><nav class=\"weeknav\" aria-label=\"Week\"><span>";
        if (today < first) {
            Date back = addDays(first, -7);
            body += "<a href=\"" + who.path + "?from=" + isoDate(back < today ? today : back) + "\">Earlier</a>";
        }
        body += "</span><strong>" + formatDate(first) + " – " + formatDate(addDays(first, 6)) + "</strong><span>";
        if (addDays(first, 6) < last) body += "<a href=\"" + who.path + "?from=" + isoDate(addDays(first, 7)) + "\">Later</a>";
        body += "</span></nav><div class=\"week\">";
        bool any = false;
        for (int i = 0; i < 7; ++i) {
            body += "<section class=\"day\"><h2>" + formatDate(addDays(first, i)) + "</h2>";
            if (days[i].empty()) body += "<p class=\"muted\">No openings</p>";
            else body += "<ul>";
            for (Instant t : days[i]) body += "<li><a class=\"slot\" href=\"" + who.path + "/book?start=" + std::to_string(t) + "\">" + formatTime(t) + "</a></li>";
            if (!days[i].empty()) body += "</ul>";
            any = any || !days[i].empty();
            body += "</section>";
        }
        body += "</div>";
        if (!any) body += "<p class=\"notice\">Nothing is open in these seven days. Try later dates.</p>";
        page(res, "Book an appointment with " + who.name, body);
    }

    /// What was chosen for an alternate time: a date and a minute of the day.
    struct Alternate { std::string day, time; };
    static constexpr int kAlternates = 3;

    /// Lists of days and times rather than free text, so most choices are valid ones.
    static std::string alternateFields(const std::vector<std::vector<Instant>>& days, const Date& today, const std::vector<Alternate>& chosen) {
        std::set<int> times;
        for (const auto& slots : days) for (Instant t : slots) times.insert(minuteOfDay(t));
        auto option = [](const std::string& value, const std::string& label, const std::string& current) {
            return "<option value=\"" + value + "\"" + (value == current ? " selected" : "") + ">" + label + "</option>";
        };
        std::string out = "<fieldset><legend>Other times when you are available</legend><p class=\"hint\">Optional. Choose open days and times. "
                          "If your first choice is not available, we can offer you one of these.</p>";
        for (int i = 0; i < kAlternates; ++i) {
            Alternate c = i < static_cast<int>(chosen.size()) ? chosen[i] : Alternate();
            std::string n = std::to_string(i + 1);
            out += "<div class=\"pair\"><select name=\"alt_day" + n + "\" aria-label=\"Day of alternate " + n + "\">" + option("", "Day", c.day);
            for (size_t d = 0; d < days.size(); ++d) {
                Date day = addDays(today, d);
                if (!days[d].empty()) out += option(isoDate(day), formatDate(day), c.day);
            }
            out += "</select><select name=\"alt_time" + n + "\" aria-label=\"Time of alternate " + n + "\">" + option("", "Time", c.time);
            for (int m : times) out += option(std::to_string(m), formatTime(localInstant({2027, 1, 4}, m)), c.time);
            out += "</select></div>";
        }
        return out + "</fieldset>";
    }

    void bookingPage(Who& who, Response& res, const AppointmentRequest& q, const std::vector<Alternate>& chosen, const std::string& error) {
        Database& db = who.db;
        Settings s = loadSettings(db);
        Date day = localDate(q.start), today = localDate(nowInstant());
        auto days = loadAvailability(db, s, today, s.horizonDays + 1);
        std::vector<Instant> open;
        for (const auto& slots : days) open.insert(open.end(), slots.begin(), slots.end());
        if (std::find(open.begin(), open.end(), q.start) == open.end()) {
            return message(res, 409, "That time is no longer available", "It may have just been confirmed for someone else. Please choose another.", who.path);
        }
        if (!error.empty()) res.status = 422;
        std::string body =
            "<p><strong>" + formatLongDate(day) + ", " + formatRange(q.start, q.start + s.appointmentMinutes * 60) + " " +
            h(zoneAbbreviation(q.start)) + "</strong><br><a href=\"" + who.path + "?from=" + isoDate(day) + "\">Choose another time</a></p>" + errorBox(error) +
            "<form class=\"stack\" method=\"post\" action=\"" + who.path + "/book\"><input type=\"hidden\" name=\"start\" value=\"" + std::to_string(q.start) +
            "\"><input type=\"hidden\" name=\"token\" value=\"" + randomToken() + "\">" +
            input("Your name", "", "name=\"name\" required maxlength=\"100\" autocomplete=\"name\"", q.name) +
            "<p class=\"hint\">Give a phone number, an email address, or both. We will use it to tell you when your appointment is confirmed.</p>" +
            input("Phone number", "", "name=\"phone\" type=\"tel\" maxlength=\"40\" autocomplete=\"tel\"", q.phone) +
            input("Best time to call", "Optional", "name=\"callback_time\" maxlength=\"100\"", q.callbackTime) +
            input("Email", "", "name=\"email\" type=\"email\" maxlength=\"254\" autocomplete=\"email\"", q.email) +
            alternateFields(days, today, chosen) +
            "<label>What is the appointment for?<small>Optional</small><textarea name=\"notes\" rows=\"4\" maxlength=\"1000\">" + h(q.notes) +
            "</textarea></label><div><button class=\"primary\">Request appointment</button></div></form>";
        page(res, "Request an appointment with " + who.name, body, "", true);
    }

    void book(Who& who, const Request& req, Response& res) {
        Database& db = who.db;
        AppointmentRequest q;
        q.start = wholeNumber(req.get_param_value("start")).value_or(0);
        q.token = req.get_param_value("token");
        q.name = oneLine(req.get_param_value("name"), 200);
        q.phone = oneLine(req.get_param_value("phone"), 60);
        q.email = oneLine(req.get_param_value("email"), 254);
        q.callbackTime = oneLine(req.get_param_value("callback_time"), 200);
        q.notes = cleanText(req.get_param_value("notes"), 4000);
        std::vector<Alternate> chosen;
        for (int i = 1; i <= kAlternates; ++i) {
            chosen.push_back({req.get_param_value("alt_day" + std::to_string(i)), req.get_param_value("alt_time" + std::to_string(i))});
        }
        if (q.name.empty()) return bookingPage(who, res, q, chosen, "Enter your name.");
        if (q.phone.empty() && q.email.empty()) return bookingPage(who, res, q, chosen, "Enter a phone number or an email address, so that we can confirm.");
        if (!q.phone.empty() && !validPhone(q.phone)) return bookingPage(who, res, q, chosen, "Check the phone number. It needs at least 7 digits.");
        if (!q.email.empty() && !validEmail(q.email)) return bookingPage(who, res, q, chosen, "Check the email address.");
        Settings s = loadSettings(db);
        for (const auto& c : chosen) {
            if (c.day.empty() && c.time.empty()) continue;
            auto day = parseDate(c.day);
            auto minute = wholeNumber(c.time);
            if (!day || !minute || *minute >= 24 * 60) return bookingPage(who, res, q, chosen, "Choose both a day and a time for each alternate, or leave both empty.");
            auto slots = loadAvailability(db, s, *day, 1)[0];
            Instant t = localInstant(*day, static_cast<int>(*minute));
            if (std::find(slots.begin(), slots.end(), t) == slots.end()) {
                std::string list;
                for (Instant open : slots) list += (list.empty() ? "" : ", ") + formatTime(open);
                return bookingPage(who, res, q, chosen, formatDateTime(t) + " is not open. " +
                                   (list.empty() ? "Nothing is open on that day." : "Open on that day: " + list + "."));
            }
            q.alternates.push_back(t);
        }
        if (!requestLimit.allow(req.remote_addr)) {
            return message(res, 429, "Too many requests", "Several appointments were already requested from your connection. Please try again in an hour.");
        }
        try {
            res.set_redirect("/request/" + requestAppointment(db, s, q), 303);
        } catch (const UserError& e) {
            message(res, 409, "That time is no longer available", "It has just been confirmed for someone else. Please choose another.", who.path);
        }
    }

    void statusPage(const Request& req, Response& res) {
        auto r = findRequest(db, req.path_params.at("token"));
        if (!r) return message(res, 404, "Request not found", "Check that you have the complete link.");
        Result who = db.query("SELECT name, page FROM administrators WHERE id = $1", {r->administrator});
        Database theirs = db.on(r->administrator);
        std::string title, text, others;
        if (r->status == "pending") {
            title = "Request received";
            text = "This time is not reserved yet: others may ask for it too. It is yours once we confirm it by phone or email.";
            auto alternates = alternateTimes(theirs, {r->id});
            for (const auto& a : alternates[r->id]) others += "<li>" + formatDateTime(a.start) + "</li>";
            if (!others.empty()) others = "<p>You can also come at:</p><ul>" + others + "</ul>";
        }
        else if (r->status == "confirmed") { title = "Appointment confirmed"; text = "We look forward to seeing you. If you cannot make this time, please contact us."; }
        else if (r->status == "declined") { title = "Request declined"; text = "We could not offer this time. Please choose another."; }
        else if (r->status == "completed") { title = "Appointment completed"; text = "Thank you for coming."; }
        else { title = "Appointment cancelled"; text = "This appointment will not take place."; }
        page(res, title, "<p><strong>" + formatLongDate(localDate(r->start)) + ", " + formatRange(r->start, r->end) + " " +
             h(zoneAbbreviation(r->start)) + "</strong><br>With " + h(who.text(0, "name")) + "<br>Reference #" + std::to_string(r->id) + "</p><p>" + text +
             "</p>" + others + "<p class=\"muted\">Save this page's address to check the status later.</p><p><a href=\"/" + h(who.text(0, "page")) + "\">See open times</a></p>", "", true);
    }

    // --------------------------------------------------------- conflict panel

    void setCookie(Response& res, const std::string& value, int seconds) {
        res.set_header("Set-Cookie", kCookie + "=" + value + "; Path=/admin; HttpOnly; SameSite=Strict; Max-Age=" +
                       std::to_string(seconds) + (config.secureCookies ? "; Secure" : ""));
    }

    void adminRoutes() {
        server.Get("/admin/login", [this](const Request&, Response& res) { loginPage(res, "", ""); });
        server.Post("/admin/login", [this](const Request& req, Response& res) {
            std::string name = oneLine(req.get_param_value("username"), 100), password = req.get_param_value("password");
            if (!loginLimit.allow(req.remote_addr)) {
                res.status = 429;
                return loginPage(res, name, "Too many attempts. Wait 15 minutes and try again.");
            }
            auto token = password.size() <= 1000 ? signIn(db, name, password) : std::nullopt;
            if (!token) {
                // A password typed in the wrong field must not end up in the record.
                const bool known = db.query("SELECT 1 FROM web_accounts WHERE username = $1", {name}).rows() > 0;
                logActivity(scheduleOf(name), "web", "failed to sign in", 0, "from " + req.remote_addr, known ? name : "(unknown)");
                res.status = 401;
                return loginPage(res, name, "The user name or password is wrong.");
            }
            logActivity(scheduleOf(name), "web", "signed in", 0, "from " + req.remote_addr, name);
            setCookie(res, *token, 12 * 3600);
            res.set_redirect("/admin", 303);
        });
        server.Get("/admin", [this](const Request& req, Response& res) {
            auto session = findSession(db, cookie(req));
            if (!session) return res.set_redirect("/admin/login", 303);
            Database mine = db.on(session->administrator);
            logActivity(mine, "web", "viewed the conflicts", 0, "", session->username);
            conflictsPage(res, *session, req.get_param_value("done"), "");
        });
        action("/admin/logout", "signed out", [this](const Request& req, const Session&) { signOut(db, cookie(req)); return "/admin/login"; });
        action("/admin/remove", "declined or cancelled an appointment", [this](const Request& req, const Session& s) {
            Database mine = db.on(s.administrator);
            removeAppointment(mine, id(req, "id"), s.username, Scope::ConflictsOnly);
            return "/admin?done=removed";
        });
        action("/admin/move", "moved an appointment", [this](const Request& req, const Session& s) {
            Database mine = db.on(s.administrator);
            auto when = parseDateTime(req.get_param_value("start"));
            if (!when) throw UserError("Choose a new date and time first.");
            bool emailed = moveAppointment(mine, id(req, "id"), *when, s.username, Scope::ConflictsOnly);
            return emailed ? "/admin?done=emailed" : "/admin?done=moved";
        });
        action("/admin/allow", "accepted an overlap", [this](const Request& req, const Session& s) {
            Database mine = db.on(s.administrator);
            allowOverlap(mine, id(req, "a"), id(req, "b"), s.username);
            return "/admin?done=allowed";
        });
    }

    /// The schedule that a web account is for; the first one for names that do not exist.
    Database scheduleOf(const std::string& username) {
        Result r = db.query("SELECT coalesce((SELECT administrator_id FROM web_accounts WHERE username = $1), (SELECT min(id) FROM administrators), 0) AS id", {username});
        return db.on(r.integer(0, "id"));
    }

    static int id(const Request& req, const char* name) {
        auto n = wholeNumber(req.get_param_value(name));
        if (!n || *n > 2147483647) throw UserError("That entry does not exist.");
        return static_cast<int>(*n);
    }

    /// A state-changing panel route: needs a session and that session's form token. The
    /// handler returns the page to go to.
    template <typename Handler>
    void action(const std::string& path, const std::string& what, Handler handler) {
        server.Post(path, [this, what, handler](const Request& req, Response& res) {
            auto session = findSession(db, cookie(req));
            if (!session) return res.set_redirect("/admin/login", 303);
            if (!constantTimeEquals(req.get_param_value("csrf"), session->csrfToken)) {
                return message(res, 403, "Request refused", "The form was out of date. Go back, reload the page and try again.");
            }
            Database mine = db.on(session->administrator);
            const auto n = wholeNumber(req.get_param_value(req.has_param("id") ? "id" : "a"));
            const int entry = n && *n <= 2147483647 ? static_cast<int>(*n) : 0;
            logActivity(mine, "web", what, entry, req.has_param("b") ? "with #" + req.get_param_value("b") : req.get_param_value("start"), session->username);
            try {
                res.set_redirect(handler(req, *session), 303);
            } catch (const UserError& e) {
                logActivity(mine, "web", "not done: " + what, entry, e.what(), session->username);
                res.status = 409;
                return conflictsPage(res, *session, "", e.what());
            }
        });
    }

    void loginPage(Response& res, const std::string& name, const std::string& error) {
        page(res, "Staff sign in", errorBox(error) + "<form class=\"stack\" method=\"post\" action=\"/admin/login\">" +
             input("User name", "", "name=\"username\" required autocomplete=\"username\"", name) +
             input("Password", "", "name=\"password\" type=\"password\" required autocomplete=\"current-password\"", "") +
             "<div><button class=\"primary\">Sign in</button></div></form>", "", true);
    }

    void conflictsPage(Response& res, const Session& session, const std::string& done, const std::string& error) {
        Database mine = db.on(session.administrator);
        ConflictList list = listConflicts(mine);
        std::string csrf = "<input type=\"hidden\" name=\"csrf\" value=\"" + session.csrfToken + "\">";
        std::string body = errorBox(error);
        if (done == "removed") body += "<p class=\"notice\" role=\"status\">The appointment was taken off the schedule.</p>";
        if (done == "moved") body += "<p class=\"notice\" role=\"status\">The appointment was moved. It cannot be emailed, so let the client know.</p>";
        if (done == "emailed") body += "<p class=\"notice\" role=\"status\">The appointment was moved. The client is being emailed.</p>";
        if (done == "allowed") body += "<p class=\"notice\" role=\"status\">The overlap was accepted.</p>";
        if (list.items.empty()) {
            body += "<p>There are no conflicts to resolve.</p>";
        } else {
            body += "<p class=\"muted\">" + std::to_string(list.total) + (list.total == 1 ? " conflict" : " conflicts") +
                    " to resolve. Look up a reference number in the staff application for client and event details.</p>";
        }
        for (const auto& c : list.items) {
            std::string when = formatLongDate(localDate(c.start)) + ", " + formatRange(c.start, c.end);
            body += "<section class=\"conflict\"><h2>" + when + "</h2>";
            if (c.competingRequests) {
                body += "<p class=\"muted\">" + std::to_string(c.sides.size()) +
                        " requests for the same time. Confirm one in the staff application, then move or decline the others.</p>";
            }
            if (c.occurrences > 1) body += "<p class=\"muted\">The first of " + std::to_string(c.occurrences) + " overlaps between these two</p>";
            body += "<div class=\"sides\">";
            for (const auto& s : c.sides) body += side(s, csrf);
            body += "</div>";
            if (!c.competingRequests) {
                body += "<form method=\"post\" action=\"/admin/allow\">" + csrf + "<input type=\"hidden\" name=\"a\" value=\"" + std::to_string(c.sides[0].id) +
                        "\"><input type=\"hidden\" name=\"b\" value=\"" + std::to_string(c.sides[1].id) + "\"><button>Keep both</button></form>";
            }
            body += "</section>";
        }
        if (list.total > static_cast<int>(list.items.size())) body += "<p class=\"muted\">The first " + std::to_string(list.items.size()) + " are shown.</p>";
        page(res, "Conflicts of " + loadSettings(mine).name, body, "<form method=\"post\" action=\"/admin/logout\">" + csrf + "<span class=\"muted\">" + h(session.username) +
             "</span> <button class=\"plain\">Sign out</button></form>");
    }

    static std::string side(const ConflictSide& s, const std::string& csrf) {
        std::string ref = "#" + std::to_string(s.id);
        std::string out = "<div><h3>" + std::string(!s.appointment ? "Calendar event " : s.status == "pending" ? "Request " : "Confirmed appointment ") + ref +
                          "</h3><p class=\"muted\">" + formatRange(s.start, s.end) + "<br>From " + h(s.origin) + "</p>";
        if (!s.appointment) return out + "<p class=\"muted\">To move this event, change it in its own calendar.</p></div>";
        std::string hidden = csrf + "<input type=\"hidden\" name=\"id\" value=\"" + std::to_string(s.id) + "\">";
        std::string alternates;
        for (Instant t : s.alternates) {
            alternates += "<form method=\"post\" action=\"/admin/move\">" + hidden + "<input type=\"hidden\" name=\"start\" value=\"" + localInputValue(t) +
                          "\"><button>" + formatDateTime(t) + "</button></form>";
        }
        if (!alternates.empty()) alternates = "<p class=\"muted also\">Move to a time the client also gave</p><div class=\"actions\">" + alternates + "</div>";
        return out + "<div class=\"actions\"><form class=\"actions\" method=\"post\" action=\"/admin/move\">" + hidden +
               "<label>New time for " + ref + "<input type=\"datetime-local\" name=\"start\" required value=\"" + localInputValue(s.start) +
               "\"></label><button>Move</button></form><form method=\"post\" action=\"/admin/remove\">" + hidden + "<button>" +
               (s.status == "pending" ? "Decline request" : "Cancel appointment") + "</button></form></div>" + alternates + "</div>";
    }
};

WebServer::WebServer(Database& db, const WebConfig& config) : impl(new Impl(db, config)) {}
WebServer::~WebServer() = default;

int WebServer::bind(const std::string& host, int port) {
    int bound = port == 0 ? impl->server.bind_to_any_port(host) : impl->server.bind_to_port(host, port) ? port : -1;
    if (bound <= 0) throw std::runtime_error("Cannot listen on " + host + ":" + std::to_string(port) + ". Is the port in use?");
    return bound;
}

void WebServer::run() { impl->server.listen_after_bind(); }
void WebServer::stop() { impl->server.stop(); }
