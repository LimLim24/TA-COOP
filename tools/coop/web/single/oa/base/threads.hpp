// SPDX-FileCopyrightText: The Open Annihilation Authors; see COPYRIGHT
// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#ifndef __wasm__
#error "Only for the isolated single-threaded browser reader"
#endif
// The engine's lock for the browser reader, which one worker runs on one
// thread: nothing contends, so nothing is locked. tools/coop/web/build.sh puts
// this folder on the WebAssembly build's include path only.
namespace oa::base::threads {
/// A lock no thread waits for.
struct Mutex {};

/// Holds a Mutex for a scope, which here does nothing.
struct LockGuard {
    /// Takes the lock.
    explicit LockGuard(Mutex&) {}
};
} // namespace oa::base::threads
