// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

/// @file
/// Renames socket_host.cpp's socket calls to the page network's
/// (web_sockets_calls.hpp). Include it last, after the system's headers.

#include "web_sockets_calls.hpp"

// Only calls are renamed, so a member or a local of one of these names is
// left alone.
#define socket(...) oa::netgame::web::open(__VA_ARGS__)
#define bind(...) oa::netgame::web::bind(__VA_ARGS__)
#define listen(...) oa::netgame::web::listen(__VA_ARGS__)
#define accept(...) oa::netgame::web::accept(__VA_ARGS__)
#define connect(...) oa::netgame::web::connect(__VA_ARGS__)
#define send(...) oa::netgame::web::send(__VA_ARGS__)
#define recv(...) oa::netgame::web::recv(__VA_ARGS__)
#define sendto(...) oa::netgame::web::sendto(__VA_ARGS__)
#define recvfrom(...) oa::netgame::web::recvfrom(__VA_ARGS__)
#define poll(...) oa::netgame::web::poll(__VA_ARGS__)
#define getsockname(...) oa::netgame::web::getsockname(__VA_ARGS__)
#define setsockopt(...) oa::netgame::web::setsockopt(__VA_ARGS__)
#define getsockopt(...) oa::netgame::web::getsockopt(__VA_ARGS__)
#define fcntl(...) oa::netgame::web::fcntl(__VA_ARGS__)
#define close(...) oa::netgame::web::close(__VA_ARGS__)
#define shutdown(...) oa::netgame::web::shutdown(__VA_ARGS__)
#define getifaddrs(...) oa::netgame::web::getifaddrs(__VA_ARGS__)
#define freeifaddrs(...) oa::netgame::web::freeifaddrs(__VA_ARGS__)
