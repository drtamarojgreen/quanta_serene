#include "FeedFetcher.h"

#include <curl/curl.h>  // on Windows, this includes the sockets
#ifndef _WIN32
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>

namespace {

constexpr size_t kMaxBytes = 10 * 1024 * 1024;

size_t receive(char* data, size_t size, size_t count, void* target) {
    auto* body = static_cast<std::string*>(target);
    if (body->size() + size * count > kMaxBytes) return 0;
    body->append(data, size * count);
    return size * count;
}

bool privateV4(std::uint32_t ip) {
    auto in = [&](std::uint32_t net, int bits) { return (ip >> (32 - bits)) == (net >> (32 - bits)); };
    return in(0x00000000, 8) || in(0x0A000000, 8) || in(0x64400000, 10) || in(0x7F000000, 8) || in(0xA9FE0000, 16) ||
           in(0xAC100000, 12) || in(0xC0000000, 24) || in(0xC0A80000, 16) || in(0xC6120000, 15) || ip >= 0xE0000000;
}

bool isPrivate(const sockaddr* address) {
    if (address->sa_family == AF_INET) {
        return privateV4(ntohl(reinterpret_cast<const sockaddr_in*>(address)->sin_addr.s_addr));
    }
    if (address->sa_family == AF_INET6) {
        const unsigned char* b = reinterpret_cast<const sockaddr_in6*>(address)->sin6_addr.s6_addr;
        static const unsigned char mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
        if (std::memcmp(b, mapped, 12) == 0) {
            return privateV4(std::uint32_t(b[12]) << 24 | std::uint32_t(b[13]) << 16 | std::uint32_t(b[14]) << 8 | b[15]);
        }
        return (b[0] & 0xE0) != 0x20;  // only 2000::/3 is public
    }
    return true;
}

/// Runs for each address actually connected to, so DNS tricks and redirects are covered.
curl_socket_t openPublicSocket(void*, curlsocktype, curl_sockaddr* a) {
    if (isPrivate(&a->addr)) return CURL_SOCKET_BAD;
    return socket(a->family, a->socktype, a->protocol);
}

}  // namespace

std::string fetchFeed(const std::string& url, bool allowPrivate) {
    static const CURLcode ready = curl_global_init(CURL_GLOBAL_DEFAULT);
    std::unique_ptr<CURL, void (*)(CURL*)> curl(ready == CURLE_OK ? curl_easy_init() : nullptr, curl_easy_cleanup);
    if (!curl) throw std::runtime_error("The HTTP client could not be started.");
    std::string body;
    CURL* c = curl.get();
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_USERAGENT, "QuantaSerene/1.0");
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, receive);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &body);
    if (!allowPrivate) {
        curl_easy_setopt(c, CURLOPT_PROXY, "");  // a proxy would hide the real destination
        curl_easy_setopt(c, CURLOPT_OPENSOCKETFUNCTION, openPublicSocket);
    }
    CURLcode result = curl_easy_perform(c);
    if (result == CURLE_WRITE_ERROR) throw std::runtime_error("The calendar is larger than 10 MB.");
    if (result != CURLE_OK) throw std::runtime_error(std::string("Could not be reached: ") + curl_easy_strerror(result));
    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    if (status != 200) throw std::runtime_error("The site answered with HTTP status " + std::to_string(status) + ".");
    return body;
}
