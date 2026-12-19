//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/text_files.h (DESIGN 614)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/os.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/text_files.h>
#include <sgcl/io/glob.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/io/watch.h>
#include <src/io/detail/task_count.h>
#include <src/io/watch_snapshot.h>   // watch_unlisted, text_files_tasks
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/timer.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/watch.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/core/utf8.h>
#include <src/core/detail/string_builder.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::io {
    namespace {
        // A file's bytes into `buffer` (sized from its stat, one byte past
        // it), grown by doubling up to room + 1: the count read, past
        // `room` for a file grown since its stat. The caller closes the
        // file whatever this answers
        expected<size_t, error> read_to_room(const io::reader& file, std::string& buffer, uint64_t room) {
            size_t got = 0;
            for (;;) {
                if (got == buffer.size()) {
                    if (buffer.size() > room) {
                        return got;
                    }
                    buffer.resize(size_t(std::min<uint64_t>(room + 1, 2 * uint64_t(buffer.size()))));
                }
                // the read's span is the buffer's room, never more
                auto n = file.read(span<byte>(reinterpret_cast<byte*>(buffer.data()) + got, buffer.size() - got));
                if (!n) {
                    return detail::fail(n.error());
                }
                if (*n == 0) {
                    return got;
                }
                got += *n;
            }
        }
    }

    expected<sorted_map<string, string>, error> read_text_files(const fs& tree, string_view pattern,
                                                                const text_files_options& options) {
        auto glob = glob_pattern::parse(string(pattern));
        if (!glob) {
            return detail::fail(glob.error());
        }
        sorted_map<string, string> out;
        uint64_t bytes = 0;
        // The tree walked without recursion (DESIGN 545): the directories
        // still to read, each listing read whole and dropped before the next
        vector<string> dirs;
        dirs.push_back(string("."));
        while (!dirs.empty()) {
            string dir = dirs.back();
            dirs.pop_back();
            auto entries = tree.read_dir(dir);
            if (!entries) {
                return detail::fail(entries.error());
            }
            // read_dir sorts by name: a directory's files in their order,
            // then its directories (pushed backwards, walked in order)
            for (size_t k = entries->size(); k-- > 0;) {
                if ((*entries)[k].is_directory()) {
                    dirs.push_back((*entries)[k].path);
                }
            }
            for (const directory_entry& e : *entries) {
                if (e.is_directory()) {
                    continue;
                }
                if (!glob->match(e.path)) {
                    continue;
                }
                if (out.size() == options.max_files) {
                    return detail::fail(error(errc::limit_exceeded, "read_text_files: more than max_files files",
                                              e.path));
                }
                // the size first: a file past the limit is never read
                auto info = tree.stat(e.path);
                if (!info) {
                    return detail::fail(info.error());
                }
                // and its type: a FIFO (or a device) matching the pattern
                // would block the reading for good (watch_text_files' worker
                // with it); a link to a regular file is one (stat follows it)
                if (!info->is_regular()) {
                    return detail::fail(error(errc::invalid_argument, "read_text_files: not a regular file", e.path));
                }
                if (info->size > options.max_bytes - bytes) {
                    return detail::fail(error(errc::limit_exceeded, "read_text_files: more than max_bytes bytes",
                                              e.path));
                }
                // read at most one byte past what the limit leaves: a file
                // grown since its stat (one being appended to, a /proc file
                // whose stat says 0) is found past the limit there, not read
                // to its end. The room saturated (max_bytes may be the
                // type's maximum): never past what a string holds, so room +
                // 1 cannot wrap and the buffer only grows
                const uint64_t room = std::min<uint64_t>(options.max_bytes - bytes, uint64_t(std::string().max_size() - 1));
                // the buffer before the open: its making throws nothing
                // between the open and the close
                std::string buffer(size_t(std::min<uint64_t>(info->size, room)) + 1, '\0');
                auto file = tree.open(e.path);
                if (!file) {
                    return detail::fail(file.error());
                }
                // The file closed when its reading ends, however it ends
                // (its end, a read's error, a file grown past its stat, a
                // throw: the buffer's growth, a program's reader): its
                // descriptor let go of now, never left to the reader's
                // collection, so a tree of many files read again and again
                // (watch_text_files) holds none of them (RULES 3.13; DESIGN
                // 1070 D2). A close's error is not the reading's: the bytes
                // are read
                expected<size_t, error> read = size_t(0);
                try {
                    read = read_to_room(*file, buffer, room);
                } catch (...) {
                    (void)file->close();
                    throw;
                }
                (void)file->close();
                if (!read) {
                    return detail::fail(read.error());
                }
                const size_t got = *read;
                if (got > room) {   // grown since its stat
                    return detail::fail(error(errc::limit_exceeded, room < options.max_bytes - bytes
                                                                          ? "read_text_files: more than a string holds"
                                                                          : "read_text_files: more than max_bytes bytes",
                                              e.path));
                }
                const std::string_view text(buffer.data(), got);
                if (!utf8::valid(text)) {
                    return detail::fail(error(errc::invalid_argument, "read_text_files: not UTF-8", e.path));
                }
                bytes += got;
                out.insert_or_assign(e.path, string(text));
            }
        }
        return out;
    }

    namespace detail {
        constinit std::atomic<void (*)()> text_files_watch_started{nullptr};
        constinit TaskCount text_files_tasks;   // a line of its own (src/io/detail/task_count.h)

        namespace {
            bool same_files(const sorted_map<string, string>& a, const sorted_map<string, string>& b) noexcept {
                if (a.size() != b.size()) {
                    return false;
                }
                auto j = b.begin();
                for (auto i = a.begin(); i != a.end(); ++i, ++j) {
                    if (!(i->first == j->first) || !(i->second == j->second)) {
                        return false;
                    }
                }
                return true;
            }

            using Files = sorted_map<string, string>;
            using FilesState = async::detail::WatchState<Files>;

            // What the version's watch keeps for the task (DESIGN 1034): the
            // stop of its io::watch, requested by the watch's close() and at
            // this object's end in the sweep, and the program's callback,
            // which the task reads only through this object, held weakly: a
            // callback that holds what holds the watch is a cycle the
            // collector takes, never a task that keeps both for good
            struct TextFilesLink
            : async::detail::WatchLink {
                TextFilesLink(tracked_ptr<void> stop_state, function<void(const error&)> handler)
                : WatchLink(std::move(stop_state))
                , on_error(std::move(handler)) {
                }

                function<void(const error&)> on_error;
            };

            // The hand-over of what watch_text_files opened (the tree, the
            // channel of its io::watch) to its task (DESIGN 1070 F4): a
            // throw of async::go comes after the runtime queued the task's
            // frame for the workers' next start, so the frame may still
            // run. Whichever takes `taken` first has them: the task at its
            // first step, or watch_text_files on the throw, which releases
            // them there; the other side leaves them alone. Managed, held
            // by both, no tracked word
            struct TextFilesStart {
                std::atomic<bool> taken{false};
            };

            void report(const function<void(const error&)>& on_error, const error& e) {
                if (on_error) {
                    on_error(e);
                } else {
                    // the line made once, at its size (RULES 4 "Text out")
                    const string m = e.message();
                    sgcl::detail::StringBuilder line;
                    line.reserve(m.size() + 19);
                    line.append(std::string_view("watch_text_files: "));
                    line.append(m.as_string_view());
                    line.append('\n');
                    (void)io::stderr.write(line.finish());
                }
            }

            // The version sent where the files differ from the newest: false
            // when the watch is gone (let go of by the program, collected)
            // or closed, the task's end. A plain function (RULES 3.5, rules
            // lint F1): the watch made of the locked state lives in this
            // frame alone, never across the task's co_await
            SGCL_NOINLINE bool send_files(const weak_ptr<FilesState>& to, Files&& next) {
                tracked_ptr<FilesState> s = to.lock();
                if (!s) {
                    return false;
                }
                const async::watch<Files> out = async::detail::WatchAccess::make(std::move(s));
                if (out.closed()) {
                    return false;
                }
                auto now = out.load();
                if (!now || !same_files(*now, next)) {
                    return out.send(std::move(next));
                }
                return true;
            }

            // A reading's error to the program's callback, while the program
            // holds the watch (the link locked in this frame alone)
            SGCL_NOINLINE void report_to(const weak_ptr<TextFilesLink>& link, const error& e) {
                if (tracked_ptr<TextFilesLink> l = link.lock()) {
                    report(l->on_error, e);
                }
            }

            // The watch closed at the task's end, if the program holds it.
            // noexcept holds: watch::close() throws only where a wake has to
            // start the workers and cannot (std::system_error), and a wake
            // starts them only while the scheduler is not running
            // (enqueue_on_workers, src/async/scheduler.cpp _start_for). This
            // runs on a worker alone (follow_text_files' end, below), where
            // the scheduler is running for the whole run of the frame:
            // scheduler::stop() marks it stopped only after it has joined
            // every worker, each leaving between frames. A wake there queues
            // the frame, never starts a thread; in a simulation's run the
            // world takes the frame before any start (review L3 of DESIGN
            // 1034)
            SGCL_NOINLINE void close_files(const weak_ptr<FilesState>& to) noexcept {
                if (tracked_ptr<FilesState> s = to.lock()) {
                    // rules-lint: ok on a worker alone, where the scheduler runs for the whole frame (the comment above): no start, no throw
                    async::detail::WatchAccess::make(std::move(s)).close();
                }
            }

            // Each change, then what came within the coalescing interval,
            // read once: a new version where the files differ, the error to
            // on_error where the reading fails. The version's watch and its
            // link (the callback) are held weakly: when the program closes
            // the watch or lets it go of (its state and link collected), the
            // link's stop ends io::watch, whose channel closes, and the task
            // ends, letting go of the tree and the watch at once (RULES 3.13;
            // DESIGN 1034). The program's stop ends io::watch the same way
            async::task<> follow_text_files(tracked_ptr<TextFilesStart> start, async::channel<watch_event> events, weak_ptr<FilesState> out,
                                            weak_ptr<TextFilesLink> link, fs tree, string pattern, text_files_options limits,
                                            duration coalesce) noexcept {
                if (start->taken.exchange(true, std::memory_order_acq_rel)) {
                    co_return;   // watch_text_files' go threw and it released the tree and the channel (TextFilesStart)
                }
                for (;;) {
                    auto first = co_await events.receive();
                    if (!first) {
                        break;
                    }
                    if (coalesce > duration::zero()) {
                        co_await async::sleep(coalesce);
                    }
                    while (events.try_receive()) {
                    }
                    bool gone = false;
                    try {
                        auto next = read_text_files(tree, pattern, limits);
                        if (!next) {
                            report_to(link, next.error());
                            continue;
                        }
                        gone = !send_files(out, std::move(*next));
                    } catch (...) {
                        // a callback of the program's that threw: the
                        // versions go on
                    }
                    if (gone) {
                        break;
                    }
                }
                // The task runs on a worker alone: async::go puts it on the
                // scheduler, and every await below is resumed by a wake that
                // queues it there. The two closes' wakes cannot throw from
                // a worker (close_files above says why), so this noexcept
                // task does not end the program on a worker it cannot start
                events.close();       // io::watch's source ended now, if it was not (its stop linked to the close)
                (void)tree.close();   // the directory's descriptor let go of with the watch (RULES 3.13)
                close_files(out);
                text_files_tasks.ended();
            }
        }
    }

    expected<async::watch<sorted_map<string, string>>, error> watch_text_files(const string& dir,
                                                                               const string& pattern,
                                                                               const watched_files_options& options,
                                                                               async::stop_token stop) {
        auto tree = dir_fs(dir);
        if (!tree) {
            return detail::fail(tree.error());
        }
        // the watch first, then the first reading (as io::watch lists after
        // its start, DESIGN 803 point 2): a save between the two is in the
        // reading or comes as an event, never unseen until another change;
        // a change between them costs one reading more. Without the
        // watch's listing: any event, an overflow too, is a reading of the tree
        // the watch's stop: the program's, and the close or the end of the
        // version's watch (its link, made below before the watch leaves)
        async::stop_source ends(stop);
        auto events = [&] {
            try {
                return detail::watch_unlisted(dir, watch_options{.recursive = true, .coalesce = options.coalesce}, ends.token());
            } catch (...) {
                (void)tree->close();   // its start refused (async::go's throw; watch_with released its own): the tree at the throw (RULES 3.13)
                throw;
            }
        }();
        if (!events) {
            (void)tree->close();
            return detail::fail(events.error());
        }
        if (auto hook = detail::text_files_watch_started.load(std::memory_order_acquire)) [[unlikely]] {
            hook();
        }
        auto first = read_text_files(*tree, pattern, options.limits);
        if (!first) {
            events->close();   // the watch's source ends at once (its stop linked to the close)
            (void)tree->close();
            return detail::fail(first.error());
        }
        async::watch<sorted_map<string, string>> out(std::move(*first));
        tracked_ptr<detail::TextFilesLink> link = make_tracked<detail::TextFilesLink>(async::detail::StopAccess::state(ends), options.on_error);
        async::detail::WatchAccess::link_on_end(out, tracked_ptr<async::detail::WatchLink>(link));
        // The task's frame made, then started. A throw of go (the
        // workers' start refused, std::system_error) comes after the frame
        // was queued for their next start: what the frame holds goes to the
        // first of the two to take it (TextFilesStart). Taken here, the tree
        // is closed at the throw and the task counted ended; the frame ends
        // at its first step. Either way the io::watch's channel is closed,
        // so its own task, already started and the holder of its source,
        // stops at its next run (DESIGN 1070 F4)
        const tracked_ptr<detail::TextFilesStart> start = make_tracked<detail::TextFilesStart>();
        detail::text_files_tasks.started();
        async::task<> task = detail::follow_text_files(start, *events, weak_ptr<detail::FilesState>(async::detail::WatchAccess::state(out)),
                                                       weak_ptr<detail::TextFilesLink>(link), *tree, pattern, options.limits, options.coalesce);
        try {
            async::go(std::move(task));
        } catch (...) {
            if (!start->taken.exchange(true, std::memory_order_acq_rel)) {
                (void)tree->close();
                detail::text_files_tasks.ended();
            }
            try {
                events->close();   // the stop recorded; a wake that cannot start the workers waits for their next start
            } catch (...) {
            }
            throw;
        }
        return out;
    }
}
