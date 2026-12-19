//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <unistd.h>

namespace sgcl::inline v1::io {
    // A progress bar on a terminal, Rust's indicatif, Python's tqdm: a
    // label, the bar, the percent, what is done of the total, the speed and
    // the time left, drawn again on one line as the work goes and no more
    // often than the interval; nothing at all where the stream is no
    // terminal (a log, a pipe), so that a program draws it unconditionally.
    // A total of 0 is a total not known (a download without a length): the
    // count and the speed alone.
    struct progress_options {
        string label;                                   // before the bar
        bool bytes = true;                              // the counts as bytes (KiB, MiB, GiB and a speed per second), else plain numbers
        int fd = 2;                                     // the terminal it draws on
        duration interval = std::chrono::milliseconds(100);   // the least time between two draws
        int columns = 0;                                // the width of the line, 0: the terminal's
    };

    namespace detail {
        // A count as text: bytes in IEC units with one decimal (999 B, 1.0
        // KiB, 12.3 MiB), or a plain number
        SGCL_API std::string progress_count(double v, bool bytes) noexcept;

        // A time left as h:mm:ss or m:ss
        SGCL_API std::string progress_time(double seconds) noexcept;

        // The line of a progress: "label [=====>    ]  42%  12.3 MiB/45.0 MiB
        // 3.1 MiB/s  0:12", the bar taking the columns the rest leaves (at
        // least 10, else none), within `columns`. The label's controls (C0,
        // C1, DEL, the separators, the controls of bidirectional text) as
        // \xHH, escape_controls: a label is often a name from elsewhere (a
        // file a server named), and ESC, BEL or CSI in it would set the
        // title or the clipboard or move the cursor at every draw. The
        // widths are columns, not bytes, and the line is cut at the end of
        // a code point (audit io-rest 10)
        SGCL_API std::string progress_line(std::string_view label, uint64_t done, uint64_t total, double elapsed, bool bytes,
                                         int columns) noexcept;

        struct ProgressState;   // src/io/progress_state.h (the library's alone)
    }

    // The bar: its counts changed from any thread (add, set), drawn by
    // whichever call finds the interval passed, the last line by finish().
    // A handle of one word, copies the same bar
    class progress {
    public:
        SGCL_API explicit progress(uint64_t total = 0, const progress_options& options = {}) noexcept;

        // n more done
        SGCL_API void add(uint64_t n) noexcept;

        // The count done now
        SGCL_API void set(uint64_t done) noexcept;

        // The total, once it is known (0: not known)
        SGCL_API void set_total(uint64_t total) noexcept;

        SGCL_API uint64_t done() const noexcept;

        SGCL_API uint64_t total() const noexcept;

        // The line as it would be drawn now, within `columns`
        SGCL_API string line(int columns = 0) const noexcept;

        // The last line drawn and a new line after it, once; nothing more
        // is drawn after it
        SGCL_API void finish() noexcept;

        // The same bar: the same state
        SGCL_INLINE_HOT friend bool operator==(const progress& a, const progress& b) noexcept {
            return a._state == b._state;
        }

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT progress(sgcl::detail::FromWord, const tracked_ptr<detail::ProgressState>& w) noexcept
        : _state(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::ProgressState>& _handle_word() noexcept {
            return _state;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::ProgressState>& _handle_word() const noexcept {
            return _state;
        }

        SGCL_API void _maybe_draw() noexcept;

        // "\r", the line, the rest of the row cleared
        SGCL_API void _draw(const char* after) noexcept;

        tracked_ptr<detail::ProgressState> _state;
    };
}
