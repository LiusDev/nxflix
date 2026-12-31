#pragma once
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <thread>

// Makes the proxy's listening socket go deaf without an error, as if the console
// had slept: a listener that nobody connects to takes its place.
inline void deafen(int port) {
    const int other = socket(AF_INET, SOCK_STREAM, 0);
    listen(other, 1);
    for (int fd = 3; fd < 256; ++fd) {
        sockaddr_in bound{};
        socklen_t size = sizeof bound, length = sizeof(int);
        int listening = 0;
        if (getsockname(fd, reinterpret_cast<sockaddr *>(&bound), &size) == 0 && ntohs(bound.sin_port) == port &&
            getsockopt(fd, SOL_SOCKET, SO_ACCEPTCONN, &listening, &length) == 0 && listening)
            dup2(other, fd);
    }
    close(other);
    std::this_thread::sleep_for(std::chrono::milliseconds(300)); // the proxy may still wait on the old one
}
