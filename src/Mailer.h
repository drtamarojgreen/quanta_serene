#ifndef MAILER_H
#define MAILER_H

#include <functional>
#include <string>

#include "Database.h"

struct MailConfig {
    std::string url;  ///< smtp://host:587 or smtps://host:465; empty = email is off
    std::string user, password, from, fromName;
};

/// Throws if email is switched on but incompletely configured.
void checkMailConfig(const MailConfig& config);

/// Sends one plain-text email. Throws on failure. Encryption is required whenever there
/// is a password to protect.
void sendEmail(const MailConfig& config, const std::string& to, const std::string& subject, const std::string& text);

using MailSender = std::function<void(const std::string& to, const std::string& subject, const std::string& text)>;

/// Sends the emails that are due, each about one appointment: that it was confirmed or
/// moved, and reminders 1 week and 1 day before it. A failed one is retried for about an hour, then
/// left for staff, who see it in the terminal application.
void sendClientEmails(Database& db, const std::string& businessName, const MailSender& send);

#endif
