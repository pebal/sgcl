//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The unmanaged memory of a program that replaces operator new itself
// (tests_codec: alloc_probe.cpp, tests_crypto: secret_bytes.cpp), where
// memory_meter counts none (memory_meter::unmanaged_counted() is false
// there): that program's operator new and delete report each block to
// own_new_probe::on_new / on_delete (own_new_probe_hooks.h, included by
// that one file), and a meter reads this thread's counts as memory_meter
// does: the most bytes held at once since it was made, the bytes and the
// blocks allocated, the largest block. A byte is a byte of the allocator's
// block (malloc_size / malloc_usable_size), except a block of 1 MiB or more
// asked that the allocator gave well over the ask (more than an eighth):
// its pages of the ask count (test-order 2026-10-14: after ImageIO had run
// in the process, macOS gave 3 MiB blocks for the webp encoder's asks of
// 2 097 408 B, 2 113 536 B on a fresh process; the survey measures what the
// code asks, not what an earlier test left in the allocator's cache). The
// calling thread only; memory
// another thread frees lowers that thread's count. Made for the memory
// survey (DESIGN 558 part 2). tests_crypto replaces the plain operator new
// only: its operator new[] (memory_meter_new.cpp's) is not counted here.
//
//     own_new_probe::meter u;
//     auto r = codec::tiff::decode(file);
//     u.stop();
//     u.peak_bytes(); u.allocated_bytes(); u.largest();
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace own_new_probe {
    struct Counters {
        int64_t live = 0;      // bytes held now by this thread's blocks
        int64_t peak = 0;      // the most `live` was since the outermost meter's start
        uint64_t bytes = 0;    // bytes allocated in all
        uint64_t count = 0;    // blocks allocated in all
        size_t largest = 0;    // the largest block since the outermost meter's start
    };

    // This thread's counts: defined by the program's operator new file
    Counters& counters() noexcept;

    class meter {
    public:
        meter() noexcept
        : _c(counters()) {
            _live0 = _c.live;
            _saved_peak = _c.peak;
            _saved_largest = _c.largest;
            _c.peak = _c.live;
            _c.largest = 0;
            _bytes0 = _c.bytes;
            _count0 = _c.count;
        }

        meter(const meter&) = delete;
        meter& operator=(const meter&) = delete;

        ~meter() {
            stop();
        }

        void stop() noexcept {
            if (_stopped) {
                return;
            }
            _peak = size_t(std::max<int64_t>(0, _c.peak - _live0));
            _bytes = size_t(_c.bytes - _bytes0);
            _count = size_t(_c.count - _count0);
            _largest = _c.largest;
            _held = size_t(std::max<int64_t>(0, _c.live - _live0));
            _c.peak = std::max(_saved_peak, _c.peak);
            _c.largest = std::max(_saved_largest, _c.largest);
            _stopped = true;
        }

        size_t peak_bytes() const noexcept {
            return _stopped ? _peak : size_t(std::max<int64_t>(0, _c.peak - _live0));
        }

        size_t allocated_bytes() const noexcept {
            return _stopped ? _bytes : size_t(_c.bytes - _bytes0);
        }

        size_t allocations() const noexcept {
            return _stopped ? _count : size_t(_c.count - _count0);
        }

        size_t largest() const noexcept {
            return _stopped ? _largest : _c.largest;
        }

        // Bytes still held at the stop that were not held at the start
        size_t held_bytes() const noexcept {
            return _stopped ? _held : size_t(std::max<int64_t>(0, _c.live - _live0));
        }

    private:
        Counters& _c;
        int64_t _live0 = 0;
        int64_t _saved_peak = 0;
        size_t _saved_largest = 0;
        uint64_t _bytes0 = 0;
        uint64_t _count0 = 0;
        bool _stopped = false;
        size_t _peak = 0, _bytes = 0, _count = 0, _largest = 0, _held = 0;
    };
}
