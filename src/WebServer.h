#ifndef WEBSERVER_H
#define WEBSERVER_H

#include <memory>
#include <string>
#include <vector>

#include "Database.h"

struct WebConfig {
    std::string businessName = "QuantaSerene";
    bool secureCookies = true;
    std::vector<std::string> trustedProxies;  ///< whose X-Forwarded-For is believed
};

/// The public booking pages and the conflict panel. The panel shows unresolved
/// conflicts only: no merged schedule, event titles or client details.
class WebServer {
public:
    WebServer(Database& db, const WebConfig& config);
    ~WebServer();
    /// Binds the address (port 0 = any free port) and returns the port. Throws on failure.
    int bind(const std::string& host, int port);
    void run();  ///< serves until stop()
    void stop();

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

#endif
