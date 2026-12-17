// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#include "web_sockets_calls.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <emscripten.h>
#include <initializer_list>
#include <new>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>

// The page's side (app.js) is globalThis.oaNet: every call below is one of
// its methods. An address crosses as four bytes then the port as two, the
// port in the machine's order. The page answers a count, or one of these.
namespace {
constexpr int web_again = -1;
constexpr int web_in_use = -2;
constexpr int web_refused = -3;
constexpr int web_reset = -4;
constexpr int web_bad = -5;
constexpr int web_in_progress = -6;
constexpr int web_not_connected = -7;

struct WireAddress {
    uint8_t ip[4]{};
    uint16_t port{};
};
} // namespace

// clang-format off
EM_JS(int, oa_web_net_open, (int stream), {
    return globalThis.oaNet ? globalThis.oaNet.open(stream) : -5;
});
EM_JS(int, oa_web_net_bind, (int fd, const uint8_t* ip, int port), {
    return globalThis.oaNet.bind(fd, HEAPU8.slice(ip, ip + 4), port);
});
EM_JS(int, oa_web_net_listen, (int fd), {
    return globalThis.oaNet.listen(fd);
});
EM_JS(int, oa_web_net_accept, (int fd), {
    return globalThis.oaNet.accept(fd);
});
EM_JS(int, oa_web_net_connect, (int fd, const uint8_t* ip, int port), {
    return globalThis.oaNet.connect(fd, HEAPU8.slice(ip, ip + 4), port);
});
EM_JS(int, oa_web_net_send, (int fd, const void* data, int bytes), {
    return globalThis.oaNet.send(fd, HEAPU8.slice(data, data + bytes));
});
EM_JS(int, oa_web_net_recv, (int fd, void* data, int bytes), {
    const got = globalThis.oaNet.recv(fd, bytes);
    if (typeof got === "number") return got;
    HEAPU8.set(got, data);
    return got.length;
});
EM_JS(int, oa_web_net_sendto, (int fd, const void* data, int bytes, const uint8_t* ip, int port), {
    return globalThis.oaNet.sendto(fd, HEAPU8.slice(data, data + bytes), HEAPU8.slice(ip, ip + 4), port);
});
EM_JS(int, oa_web_net_recvfrom, (int fd, void* data, int bytes, uint8_t* ip, uint16_t* port), {
    const got = globalThis.oaNet.recvfrom(fd, bytes);
    if (typeof got === "number") return got;
    HEAPU8.set(got.data, data);
    HEAPU8.set(got.ip, ip);
    HEAPU16[port >> 1] = got.port;
    return got.data.length;
});
EM_JS(int, oa_web_net_state, (int fd), {
    return globalThis.oaNet ? globalThis.oaNet.state(fd) : 8;
});
EM_JS(int, oa_web_net_error, (int fd), {
    return globalThis.oaNet.error(fd);
});
EM_JS(int, oa_web_net_name, (int fd, uint8_t* ip, uint16_t* port, int peer), {
    const got = globalThis.oaNet.name(fd, peer);
    if (typeof got === "number") return got;
    HEAPU8.set(got.ip, ip);
    HEAPU16[port >> 1] = got.port;
    return 0;
});
EM_JS(int, oa_web_net_close, (int fd), {
    return globalThis.oaNet ? globalThis.oaNet.close(fd) : -5;
});
EM_JS(int, oa_web_net_address, (uint8_t* ip), {
    if (!globalThis.oaNet || !globalThis.oaNet.ip) return -5;
    HEAPU8.set(globalThis.oaNet.ip, ip);
    return 0;
});
EM_ASYNC_JS(void, oa_web_net_wait, (int milliseconds), {
    await new Promise(function (resolve) { setTimeout(resolve, milliseconds); });
});
// clang-format on

namespace oa::netgame::web {
namespace {

int fail(int answer) noexcept {
    switch (answer) {
    case web_again:
        errno = EAGAIN;
        break;
    case web_in_use:
        errno = EADDRINUSE;
        break;
    case web_refused:
        errno = ECONNREFUSED;
        break;
    case web_reset:
        errno = ECONNRESET;
        break;
    case web_in_progress:
        errno = EINPROGRESS;
        break;
    case web_not_connected:
        errno = ENOTCONN;
        break;
    default:
        errno = EBADF;
        break;
    }
    return -1;
}

bool read_address(const sockaddr* address, socklen_t length, WireAddress* out) noexcept {
    if (address == nullptr || length < sizeof(sockaddr_in) || address->sa_family != AF_INET) {
        errno = EAFNOSUPPORT;
        return false;
    }
    sockaddr_in in{};
    std::memcpy(&in, address, sizeof in);
    std::memcpy(out->ip, &in.sin_addr, 4);
    out->port = ntohs(in.sin_port);
    return true;
}

void write_address(const WireAddress& from, sockaddr* address, socklen_t* length) noexcept {
    if (address == nullptr || length == nullptr)
        return;
    sockaddr_in in{};
    in.sin_family = AF_INET;
    in.sin_port = htons(from.port);
    std::memcpy(&in.sin_addr, from.ip, 4);
    const socklen_t bytes = *length < sizeof in ? *length : static_cast<socklen_t>(sizeof in);
    std::memcpy(address, &in, bytes);
    *length = sizeof in;
}

} // namespace

int open(int family, int type, int) noexcept {
    if (family != AF_INET || (type != SOCK_STREAM && type != SOCK_DGRAM)) {
        errno = EAFNOSUPPORT;
        return -1;
    }
    const int fd = oa_web_net_open(type == SOCK_STREAM ? 1 : 0);
    return fd < 0 ? fail(fd) : fd;
}

int bind(int fd, const sockaddr* address, socklen_t length) noexcept {
    WireAddress to;
    if (!read_address(address, length, &to))
        return -1;
    const int answer = oa_web_net_bind(fd, to.ip, to.port);
    return answer < 0 ? fail(answer) : 0;
}

int listen(int fd, int) noexcept {
    const int answer = oa_web_net_listen(fd);
    return answer < 0 ? fail(answer) : 0;
}

int accept(int fd, sockaddr* address, socklen_t* length) noexcept {
    const int accepted = oa_web_net_accept(fd);
    if (accepted < 0)
        return fail(accepted);
    WireAddress peer;
    if (oa_web_net_name(accepted, peer.ip, &peer.port, 1) == 0)
        write_address(peer, address, length);
    return accepted;
}

int connect(int fd, const sockaddr* address, socklen_t length) noexcept {
    WireAddress to;
    if (!read_address(address, length, &to))
        return -1;
    const int answer = oa_web_net_connect(fd, to.ip, to.port);
    return answer < 0 ? fail(answer) : 0;
}

ssize_t send(int fd, const void* data, size_t bytes, int) noexcept {
    const int answer = oa_web_net_send(fd, data, static_cast<int>(bytes));
    return answer < 0 ? fail(answer) : answer;
}

ssize_t recv(int fd, void* data, size_t bytes, int) noexcept {
    const int answer = oa_web_net_recv(fd, data, static_cast<int>(bytes));
    return answer < 0 ? fail(answer) : answer;
}

ssize_t sendto(
    int fd, const void* data, size_t bytes, int, const sockaddr* address, socklen_t length
) noexcept {
    WireAddress to;
    if (!read_address(address, length, &to))
        return -1;
    const int answer = oa_web_net_sendto(fd, data, static_cast<int>(bytes), to.ip, to.port);
    return answer < 0 ? fail(answer) : answer;
}

ssize_t
recvfrom(int fd, void* data, size_t bytes, int, sockaddr* address, socklen_t* length) noexcept {
    WireAddress from;
    const int answer = oa_web_net_recvfrom(fd, data, static_cast<int>(bytes), from.ip, &from.port);
    if (answer < 0)
        return fail(answer);
    write_address(from, address, length);
    return answer;
}

namespace {

int poll_once(pollfd* entries, nfds_t count) noexcept {
    int ready = 0;
    for (nfds_t i = 0; i < count; ++i) {
        const int state = oa_web_net_state(entries[i].fd);
        short found = 0;
        if ((state & 1) != 0 && (entries[i].events & POLLIN) != 0)
            found |= POLLIN;
        if ((state & 2) != 0 && (entries[i].events & POLLOUT) != 0)
            found |= POLLOUT;
        if ((state & 4) != 0)
            found |= POLLERR;
        if ((state & 8) != 0)
            found |= POLLNVAL;
        entries[i].revents = found;
        ready += found != 0 ? 1 : 0;
    }
    return ready;
}

} // namespace

int poll(pollfd* entries, nfds_t count, int wait_ms) noexcept {
    // What the other pages sent reaches this page only while the game has
    // handed the page's thread back to the browser, so a wait hands it back
    // a few milliseconds at a time: a loop that waits for an answer would
    // otherwise spin until its time ran out with the answer still unseen.
    constexpr int slice_ms = 4;
    int ready = poll_once(entries, count);
    const double start = emscripten_get_now();
    while (ready == 0 && wait_ms != 0) {
        const double waited = emscripten_get_now() - start;
        if (wait_ms > 0 && waited >= wait_ms)
            break;
        const double left = wait_ms > 0 ? wait_ms - waited : slice_ms;
        oa_web_net_wait(left < slice_ms ? static_cast<int>(left) + 1 : slice_ms);
        ready = poll_once(entries, count);
    }
    return ready;
}

int getsockname(int fd, sockaddr* address, socklen_t* length) noexcept {
    WireAddress own;
    const int answer = oa_web_net_name(fd, own.ip, &own.port, 0);
    if (answer < 0)
        return fail(answer);
    write_address(own, address, length);
    return 0;
}

int setsockopt(int, int, int, const void*, socklen_t) noexcept {
    return 0;
}

int getsockopt(int fd, int level, int name, void* value, socklen_t* length) noexcept {
    if (level != SOL_SOCKET || name != SO_ERROR || value == nullptr || length == nullptr ||
        *length < sizeof(int)) {
        errno = ENOPROTOOPT;
        return -1;
    }
    const int answer = oa_web_net_error(fd);
    int error = 0;
    if (answer < 0) {
        (void)fail(answer);
        error = errno;
    }
    std::memcpy(value, &error, sizeof error);
    *length = sizeof error;
    return 0;
}

int fcntl(int, int, int) noexcept {
    return 0; // every socket here is already non-blocking
}

int close(int fd) noexcept {
    const int answer = oa_web_net_close(fd);
    return answer < 0 ? fail(answer) : 0;
}

int shutdown(int, int) noexcept {
    return 0;
}

// The one interface listed: this page's address on the pages' network. The
// entry comes first, so the list's pointer is the block's.
struct Listed {
    ifaddrs entry{};
    sockaddr_in address{};
    sockaddr_in netmask{};
    sockaddr_in broadcast{};
    char name[8]{'p', 'a', 'g', 'e', 's', '0', 0, 0};
};

int getifaddrs(ifaddrs** out) noexcept {
    uint8_t ip[4]{};
    if (out == nullptr || oa_web_net_address(ip) != 0) {
        errno = ENETDOWN;
        return -1;
    }
    auto* listed = new (std::nothrow) Listed{};
    if (listed == nullptr) {
        errno = ENOMEM;
        return -1;
    }
    const uint8_t mask[4] = {255, 255, 255, 0};
    const uint8_t all[4] = {ip[0], ip[1], ip[2], 255};
    for (sockaddr_in* each : {&listed->address, &listed->netmask, &listed->broadcast})
        each->sin_family = AF_INET;
    std::memcpy(&listed->address.sin_addr, ip, 4);
    std::memcpy(&listed->netmask.sin_addr, mask, 4);
    std::memcpy(&listed->broadcast.sin_addr, all, 4);
    listed->entry.ifa_name = listed->name;
    listed->entry.ifa_flags = IFF_UP | IFF_RUNNING | IFF_BROADCAST;
    listed->entry.ifa_addr = reinterpret_cast<sockaddr*>(&listed->address);
    listed->entry.ifa_netmask = reinterpret_cast<sockaddr*>(&listed->netmask);
    listed->entry.ifa_broadaddr = reinterpret_cast<sockaddr*>(&listed->broadcast);
    *out = &listed->entry;
    return 0;
}

void freeifaddrs(ifaddrs* listed) noexcept {
    delete reinterpret_cast<Listed*>(listed);
}

} // namespace oa::netgame::web
