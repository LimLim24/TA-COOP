// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#ifndef __wasm__
#error "Only for the isolated single-threaded browser reader"
#endif
namespace oa::base::threads {
struct Mutex {};

struct LockGuard {
    explicit LockGuard(Mutex&) {}
};
} // namespace oa::base::threads
