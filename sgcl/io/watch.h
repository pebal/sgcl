//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>

#include <cstdint>

namespace sgcl::inline v1::io {
    // The changes of the file system as they come (Go has none in its
    // standard library; fsnotify is a module of its own): a file, or the
    // entries of a directory (its whole tree when recursive), watched from
    // now on, the events a channel that a task co_awaits, a thread receives
    // on, a select takes as a case, as async::signals and size_changes give
    // theirs. macOS: FSEvents (CoreServices), the stream of file events; a
    // file is watched through its directory. After a delivery the library
    // adds the coalescing interval; the delivery itself is the system's
    // daemon's, which promises no time: under load it may give one stream
    // nothing for minutes (DESIGN 995), and the watch then sends nothing,
    // which a program cannot tell from no change. Not caught: a change the
    // daemon never delivers and flags no loss for. It holds while the daemon
    // is the watch's only source of events; lifting it takes a kqueue note
    // per watched directory with the listings compared. Linux: inotify, a watch per directory, the new ones of a
    // recursive watch added as they come (written to the pattern, not run
    // here). Windows: ReadDirectoryChangesW (detail/win_watch.h, compile-
    // checked only). The system's side touches nothing of the library's: it
    // leaves plain records under a lock and wakes a task of the library on
    // the reactor, which merges a path's records within the coalescing
    // interval, gives each path back under the path the program named, and
    // sends the events.

    // What happened to a path; an event may carry several (macOS merges the
    // operations of a path that come close together into one event)
    enum class watch_op : uint8_t {
        created = 1,
        modified = 2,
        removed = 4,
        renamed = 8,      // either name of a rename: a stat tells the new from the old
        attribute = 16,   // the permissions, the owner, the times, the extended attributes
        overflow = 32,    // events were lost (the system's queue, or the records waiting) or the system could not name a path
                          // (macOS: past about 1000 bytes, told as a rescan of an ancestor); with the watched path: the watch
                          // rescanned and sent what changed before it; with none: rescan what matters
    };

    SGCL_INLINE_HOT constexpr watch_op operator|(watch_op a, watch_op b) noexcept {
        return static_cast<watch_op>(static_cast<unsigned>(a) | static_cast<unsigned>(b));
    }

    SGCL_INLINE_HOT constexpr bool operator&(watch_op a, watch_op b) noexcept {
        return (static_cast<unsigned>(a) & static_cast<unsigned>(b)) != 0;
    }

    // One change: the path, what happened to it, whether it is a directory
    struct watch_event {
        string path;                       // the watched path as given, joined with the part below it; an overflow's: the watched path, or empty
        watch_op ops = watch_op(0);        // what happened, or-ed
        bool is_directory = false;
    };

    // How a path is watched
    struct watch_options {
        bool recursive = false;                       // a directory's whole tree, not only its entries
        duration coalesce = 50 * millisecond;         // the events of a path within it merged into one; zero: none
    };

    // The changes of a file, or of a directory's entries (its tree when
    // recursive), made from the call on (a change made just before it may
    // come too: on macOS, on a quiet machine, a write made just before the
    // call came, none made 200 ms or more before, whatever the coalescing
    // interval; under load as far back as the system's daemon is behind),
    // as a channel of 64 events: a slow receiver
    // holds the events back, past 65536 records waiting they are dropped.
    // Events lost so, or by the system (its queue full under load), are
    // found again: the watch lists what it watches at the start (about 41
    // bytes an entry, kept while it runs; a directory of 50 000 files on
    // macOS: 2 MB, 40 to 100 ms by the system's load) and folds in what it
    // tells since; at a loss it lists it again on the blocking pool, sends
    // what differs (created, removed, modified, attribute; a path told since
    // may come again as modified), then one `overflow` naming the watched
    // path. An overflow with an empty path: the watch could not tell (its
    // listing past 32 MB, a directory it could not list or watch), the
    // program's to rescan. The channel ends, closed, when the stop is
    // requested; a close() of the channel by the program ends the watch at
    // once, its system resources let go of (the channel's close stops the
    // watch's own stop). Paths
    // come back under the path the program named (the system's real path
    // replaced by it). A path that is not there is an error now
    // (is_not_found()); a system with no watch of its own, ENOTSUP;
    // std::system_error when the reactor's thread cannot be made
    SGCL_API expected<async::channel<watch_event>, error> watch(const string& path, const watch_options& options = {}, async::stop_token stop = {});
}
