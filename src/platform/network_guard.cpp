#include "network_guard.hpp"

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <strings.h>
#include <sys/socket.h>

#include <cerrno>
#include <cstdio>
#include <mutex>
#include <set>

namespace {
std::mutex mutex;
std::string allowedHost;
in_port_t allowedPort = 0;       // network byte order
std::set<in_addr_t> allowedIps;  // filled from the server's own DNS answers
} // namespace

void pp::allowOnlyServer(const Url &server) {
    std::lock_guard<std::mutex> lock(mutex);
    allowedHost = server.host;
    allowedPort = htons(uint16_t(server.port));
    allowedIps.clear();
    in_addr ip;
    if (inet_pton(AF_INET, server.host.c_str(), &ip) == 1) allowedIps.insert(ip.s_addr);
}

#ifndef __SWITCH__
extern "C" {

int __real_connect(int fd, const sockaddr *address, socklen_t length);
int __real_getaddrinfo(const char *node, const char *service, const addrinfo *hints, addrinfo **out);

int __wrap_connect(int fd, const sockaddr *address, socklen_t length) {
    bool allowed = false;
    if (address && address->sa_family == AF_INET && length >= sizeof(sockaddr_in)) {
        const auto *in = reinterpret_cast<const sockaddr_in *>(address);
        std::lock_guard<std::mutex> lock(mutex);
        allowed = in->sin_port == allowedPort && allowedIps.count(in->sin_addr.s_addr) > 0;
    }
    if (allowed) return __real_connect(fd, address, length);
    std::fprintf(stderr, "network guard: blocked a connection\n");
    errno = EACCES;
    return -1;
}

int __wrap_getaddrinfo(const char *node, const char *service, const addrinfo *hints, addrinfo **out) {
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!node || strcasecmp(node, allowedHost.c_str()) != 0) {
            std::fprintf(stderr, "network guard: blocked a name lookup\n");
            return EAI_FAIL;
        }
    }
    const int rc = __real_getaddrinfo(node, service, hints, out);
    if (rc == 0) {
        std::lock_guard<std::mutex> lock(mutex);
        for (const addrinfo *a = *out; a; a = a->ai_next)
            if (a->ai_family == AF_INET)
                allowedIps.insert(reinterpret_cast<const sockaddr_in *>(a->ai_addr)->sin_addr.s_addr);
    }
    return rc;
}

ssize_t __wrap_sendto(int, const void *, size_t, int, const sockaddr *, socklen_t) {
    std::fprintf(stderr, "network guard: blocked a datagram\n");
    errno = EACCES;
    return -1;
}

} // extern "C"
#endif // __SWITCH__: use libmpv's native networking without interposition
