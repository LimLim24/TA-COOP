// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

/// @file
/// The sockets socket_host.cpp opens, for the game built for a browser.
///
/// web_sockets.hpp renames socket_host.cpp's calls to these.
///
/// A page has no sockets of this kind. The page that starts the game
/// (tools/coop/web/engine-app/app.js) joins a private network of the pages
/// playing together, which its server relays (page_network.py), and these
/// calls put the game's datagrams and connections on it. Each takes what the
/// POSIX call of its name takes and answers as that call does, for the few
/// forms socket_host.cpp uses: IPv4, never blocking. Without the page's
/// network every socket fails to open, as on a machine with no network.

#include <ifaddrs.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>

namespace oa::netgame::web {

int open(int family, int type, int protocol) noexcept;
int bind(int fd, const sockaddr* address, socklen_t length) noexcept;
int listen(int fd, int backlog) noexcept;
int accept(int fd, sockaddr* address, socklen_t* length) noexcept;
int connect(int fd, const sockaddr* address, socklen_t length) noexcept;
ssize_t send(int fd, const void* data, size_t bytes, int flags) noexcept;
ssize_t recv(int fd, void* data, size_t bytes, int flags) noexcept;
ssize_t sendto(
    int fd, const void* data, size_t bytes, int flags, const sockaddr* address, socklen_t length
) noexcept;
ssize_t recvfrom(
    int fd, void* data, size_t bytes, int flags, sockaddr* address, socklen_t* length
) noexcept;
int poll(pollfd* entries, nfds_t count, int wait_ms) noexcept;
int getsockname(int fd, sockaddr* address, socklen_t* length) noexcept;
int setsockopt(int fd, int level, int name, const void* value, socklen_t length) noexcept;
int getsockopt(int fd, int level, int name, void* value, socklen_t* length) noexcept;
int fcntl(int fd, int command, int value = 0) noexcept;
int close(int fd) noexcept;
int shutdown(int fd, int how) noexcept;
int getifaddrs(ifaddrs** out) noexcept;
void freeifaddrs(ifaddrs* listed) noexcept;

}

