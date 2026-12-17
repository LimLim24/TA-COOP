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

/// Opens a stream (SOCK_STREAM) or datagram (SOCK_DGRAM) socket, as socket() does.
int open(int family, int type, int protocol) noexcept;
/// Takes a port on this page's address, or any free one for port 0.
int bind(int fd, const sockaddr* address, socklen_t length) noexcept;
/// Lets the other pages connect to a bound stream socket.
int listen(int fd, int backlog) noexcept;
/// Takes the next page that connected, or fails with EAGAIN.
int accept(int fd, sockaddr* address, socklen_t* length) noexcept;
/// Starts a connection to another page's address; it fails with EINPROGRESS until made.
int connect(int fd, const sockaddr* address, socklen_t length) noexcept;
/// Sends bytes on a connection.
ssize_t send(int fd, const void* data, size_t bytes, int flags) noexcept;
/// Takes bytes a connection received; 0 once the other end has closed.
ssize_t recv(int fd, void* data, size_t bytes, int flags) noexcept;
/// Sends one datagram to a page, or to every page for a broadcast address.
ssize_t sendto(
    int fd, const void* data, size_t bytes, int flags, const sockaddr* address, socklen_t length
) noexcept;
/// Takes the next datagram received and who sent it.
ssize_t recvfrom(
    int fd, void* data, size_t bytes, int flags, sockaddr* address, socklen_t* length
) noexcept;
/// Says which sockets are ready, handing the page back to the browser while it waits.
int poll(pollfd* entries, nfds_t count, int wait_ms) noexcept;
/// Gives a socket's own address and port.
int getsockname(int fd, sockaddr* address, socklen_t* length) noexcept;
/// Accepts every option: none means anything between pages.
int setsockopt(int fd, int level, int name, const void* value, socklen_t length) noexcept;
/// Gives SO_ERROR: why a connection could not be made, or 0.
int getsockopt(int fd, int level, int name, void* value, socklen_t* length) noexcept;
/// Accepts every command: a socket here never blocks.
int fcntl(int fd, int command, int value = 0) noexcept;
/// Closes a socket and frees its port.
int close(int fd) noexcept;
/// Does nothing: closing ends a connection here.
int shutdown(int fd, int how) noexcept;
/// Lists the one interface: this page's address on the pages' network.
int getifaddrs(ifaddrs** out) noexcept;
/// Frees what getifaddrs() listed.
void freeifaddrs(ifaddrs* listed) noexcept;

} // namespace oa::netgame::web
