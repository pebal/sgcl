//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Whether a call lets plain memory go with a secret still in it: the
// blocks operator new gives on this thread between begin and end (at most
// 1024 of them) remembered with their sizes, and each one freed meanwhile
// searched for the text (or for any piece of it of a given length). The
// crypto test programs' operator new is freed_watch.cpp's, which keeps the
// watch; every program whose tests call it compiles that unit (DESIGN 1105).
#pragma once

#include <cstddef>

namespace crypto_test {
    void begin_freed_watch(const char* text, size_t n) noexcept;

    // The same for any piece of `piece` consecutive bytes of the text: what
    // a hash state's unprocessed tail or a part of a password looks like
    void begin_freed_watch(const char* text, size_t n, size_t piece) noexcept;

    // How many of the blocks given since begin were freed so far, with the
    // text or without: what shows that a call let a block go at all
    size_t freed_watch_blocks() noexcept;

    // How many blocks were freed holding the text since begin, the watch
    // going on (a count between two calls of one watch)
    size_t freed_watch_count() noexcept;

    // How many blocks were freed holding the text since begin
    size_t end_freed_watch() noexcept;

    // The same over every thread's blocks: for work that runs on the
    // runtime's workers (a server's or a client's coroutines). The blocks
    // allocated by any thread between begin and end (at most 65536 of them)
    // remembered, each one freed meanwhile searched for the text; one watch
    // at a time
    void begin_freed_watch_all_threads(const char* text, size_t n) noexcept;
    size_t end_freed_watch_all_threads() noexcept;

    // The quarantine (package 1271, the secret surface's tests): every block
    // of operator new freed on any thread between begin_quarantine and
    // end_quarantine is kept, not given back, and searched at the end for
    // each secret given there and for its encoded forms: the bytes, hex in
    // lower and upper case, base64 in the standard and the URL alphabet at
    // each of the three alignments a secret may start at, base32 (an OTP
    // key's) at each of its five, and UTF-16 little and big endian; any piece
    // of a form as long as its share of 12 bytes of the secret (12 bytes, 24
    // hex digits, 16 base64 or 19 base32 characters, 24 UTF-16 bytes; a
    // shorter secret whole) counts, so that a PEM body broken into
    // lines or a hash's tail is found too. A secret made inside the watched
    // call (a generated key) is named at the end. What it does not see: a
    // block of the collector's managed memory (a sgcl::string, a managed
    // array), which no operator new gives; a block of an aligned operator new
    // (not replaced here); a block freed past the 65536th (given back
    // unsearched, counted in `missed`); secrets past 4096 bytes in all. A
    // block allocated before begin is searched over malloc_size's bytes, the
    // others over the size asked for. One quarantine at a time, never
    // together with begin_freed_watch_all_threads.
    struct quarantine_secret {
        const void* data;
        size_t size;
    };

    struct quarantine_result {
        size_t blocks = 0;        // the blocks freed and searched
        size_t with_secret = 0;   // of them, those holding a secret in some form
        size_t missed = 0;        // freed past the table's room, given back unsearched
        const char* form = "";    // the form of the first one found ("bytes", "hex", "HEX", "base64", ...)
        size_t secret = 0;        // which secret it held, an index into end_quarantine's array
    };

    void begin_quarantine() noexcept;
    quarantine_result end_quarantine(const quarantine_secret* secrets, size_t count) noexcept;

    // operator new counted on this thread between begin and end (the
    // allocations of a call, secret_bytes.cpp's tests)
    void begin_new_count() noexcept;
    size_t end_new_count() noexcept;
}
