//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// A thread's std::thread::id as the word the engine keeps of it
// (sgcl/core/detail/thread.h: Thread::Data::thread), and back: the public
// header holds the word, so that it needs no <thread>; the library writes
// the word at a thread's registration and turns it into the std::thread::id
// where a diagnostic reports the thread (collector::referrer::thread). The
// bytes of the id are copied both ways: std::thread::id is trivially
// copyable (a pthread_t on POSIX, a number on Windows), and an object copied
// out to bytes and back holds its value.

#include <cstdint>
#include <cstring>
#include <thread>
#include <type_traits>

namespace sgcl::inline v1::detail {
    static_assert(sizeof(std::thread::id) <= sizeof(uint64_t), "std::thread::id does not fit the engine's word (Thread::Data::thread)");
    static_assert(std::is_trivially_copyable_v<std::thread::id>, "std::thread::id is not trivially copyable");

    inline uint64_t thread_word(std::thread::id id) noexcept {
        uint64_t word = 0;
        std::memcpy(&word, &id, sizeof id);
        return word;
    }

    inline std::thread::id thread_of_word(uint64_t word) noexcept {
        std::thread::id id;
        std::memcpy(&id, &word, sizeof id);
        return id;
    }
}
