//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/diagnostics.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/diagnostics.h>

#include <atomic>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

namespace sgcl::inline v1::detail {
    constinit std::atomic<DiagnosticSink> diagnostic_sink = {nullptr};

    void diagnostic_line(int level, const std::string& line) noexcept {
        if (auto sink = diagnostic_sink.load(std::memory_order_acquire)) {
            sink(level, line.data(), line.size());
            return;
        }
        // Unformatted, the new line with it, then the flush endl gave: the
        // formatted << of libc++ resets the stream's width (ios_base::width,
        // a plain field) after each insertion, and the collector's thread
        // and a thread's force_collect writing at once raced on it under
        // the thread sanitizer (tests_slog_collector_log). write() and
        // flush() only read the stream's state; stdout's own lock orders the
        // bytes, a line whole. The same bytes as before.
        std::string whole;
        whole.reserve(line.size() + 1);
        whole.append(line);
        whole.push_back('\n');
        std::cout.write(whole.data(), std::streamsize(whole.size()));
        std::cout.flush();
    }

    std::string diagnostic_thread_id() {
        std::ostringstream s;
        s << std::this_thread::get_id();
        return s.str();
    }
}
