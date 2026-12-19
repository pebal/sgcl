//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The net of a test's wait for a change the system delivers to io::watch
// (and to what is built on it: watch_text_files, follow, live_reload): a net
// against a hang, never a bound on the delivery, which is the system's. On
// macOS the events come from FSEvents through its daemon (fseventsd, one per
// machine, every file system's events), which falls behind while the
// machine's file-system work keeps it busy, and a stream waits with it:
// measured (fix-watch-load) 93 s before the first callback of a stream made
// after FiftyThousandFiles (its 50 000 files made and removed) with the
// daemon at a full core; (fix-io-watch-first-event, DESIGN 995, the daemon at
// 90-260 % CPU beside four agents' builds) 6-15 s for a save of a plain
// FSEvents stream of no library while a kqueue note on the same directory
// came in 0.3-2.5 ms, and after a burst of another process (20 000 files
// made and removed in 2.4 s) 250 s before the first callback of a stream
// made right after it, the library's and a plain process's alike, the
// library's part after the callback the coalescing interval and under a
// millisecond. 300 s is three times the first figure and above the rest; it
// is no bound: a stream made right after 50 000 files were made and removed
// (FiftyThousandFiles' burst) got no callback in 300 s once, and a test then
// fails naming the system. Times four under a sanitizer, which
// stretches the system's delivery and the library's. A test that needs to
// know which side was late reads io::detail::watch_deliveries
// (src/io/watch_snapshot.h): on macOS the batches the system handed to the
// watches of the process, on Linux the watch's task's reads of inotify.
// The net is a test's, not a wait's: tests/io/watch.cpp's waits of one test
// share it (SystemNet), so that they end inside the per-test watchdog
// (tests/common/watchdog.h) while the daemon is behind.
#pragma once

#include <chrono>

namespace sgcl_test {
#if defined(SGCL_TSAN) || defined(SGCL_ASAN)
    inline constexpr int FsEventsStretch = 4;   // a sanitizer stretches the system's delivery and ours
#else
    inline constexpr int FsEventsStretch = 1;
#endif

    inline constexpr auto FsEventsNet = std::chrono::seconds(300 * FsEventsStretch);
}
