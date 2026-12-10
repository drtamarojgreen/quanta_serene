#ifndef FEEDFETCHER_H
#define FEEDFETCHER_H

#include <string>

/// Downloads a calendar over HTTP(S), with limits on time, size and redirects. Unless
/// `allowPrivate`, refuses to connect to loopback and private network addresses, so a
/// booking site cannot redirect the server to internal services. Throws on failure.
std::string fetchFeed(const std::string& url, bool allowPrivate);

#endif
