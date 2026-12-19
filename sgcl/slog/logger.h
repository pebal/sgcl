//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/writer.h>
#include <sgcl/slog/detail/render.h>
#include <sgcl/slog/detail/value.h>
#include <sgcl/slog/handler.h>
#include <sgcl/slog/level.h>
#include <sgcl/slog/record.h>
#include <sgcl/slog/detail/output.h>
#include <sgcl/slog/detail/owned.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/decision.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/async/task_local.h>
#include <sgcl/io/os.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::slog {
    class logger;

    namespace detail {
        //----------------------------------------------------------------
        // The attributes a logger keeps: with() and group()
        //----------------------------------------------------------------
        // The logger's attributes by the group they were given in: level 0
        // before any group(), level k after the k-th. Copied, as a
        // record's clone is, into the context's own memory; rendered once
        // for both handlers (what slog calls preformatted attributes) and
        // kept as a tree for a handler of the program
        struct ContextLevel {
            const char* name = "";
            size_t name_n = 0;
            Attr* a = nullptr;
            size_t n = 0;
        };

        // First, the context's own block of its arena, holds a with() of
        // two attributes whole (about 280 bytes: the two, their keys and
        // a short text, and the tree's three), so a per-request
        // with("request_id", id) is this one managed object and its
        // levels; a larger one goes on into blocks sized to it
        struct Context {
            static constexpr size_t First = 320;

            Context() noexcept {
                arena.start(first, First);
            }

            Arena arena;
            // plain, the four below: built once and kept; a with() let go of holds less of them than of its managed copy,
            // whose pages bring the cycle (0.05 of it for one short attribute, 1.06 for eight of 192 bytes: DESIGN 1419)
            std::vector<ContextLevel> levels;   // plain: the logger's context (with() and group() of the program), as above
            const Attr* tree = nullptr;     // levels as groups, a Splice where the call's go
            size_t tree_n = 0;
            // plain: the logger's context rendered once, the program's fields, as above
            std::string pre_text;           // " a=1 g.b=2"
            // plain: the logger's group prefix, the program's names, as above
            std::string prefix_text;        // "g.h." for the call's keys
            // plain: the logger's context rendered once, the program's fields, as above
            std::string pre_json;           // ",\"a\":1,\"g\":{\"b\":2"
            size_t opened = 0;              // the groups pre_json opened
            bool json_open = false;         // pre_json ends in an object just opened: no comma before the next
            alignas(16) char first[First];
        };

        // The redaction and the hook a context is written with (a logger's;
        // with_context's: the default redaction, no hook)
        struct ContextRules {
            const Redact* redact = nullptr;
            const void* hook = nullptr;
        };

        // The groups of levels 1..G as a tree whose innermost group ends in
        // the Splice, and the two renderings, from the copied levels (data
        // alone: a copy reads nothing of the program's)
        SGCL_API void build_context(Context& c, const ContextRules& rules) noexcept;

        SGCL_API void copy_levels(Context& c, const Context* old, Lines& w) noexcept;

        SGCL_API tracked_ptr<Context> context_with(const Context* old, const Attr* a, size_t n, const ContextRules& rules = {});

        SGCL_API tracked_ptr<Context> context_group(const Context* old, const char* name, size_t name_n, const ContextRules& rules = {}) noexcept;

        // The default redaction compiled once (options::redact as
        // default_redact() gives it): what with_context's attributes are
        // written with, and a logger of the default list shares; its
        // address, for the look at whether a logger's is it
        SGCL_API tracked_ptr<Redact> default_redact_state() noexcept;

        SGCL_API const Redact* default_redact_address() noexcept;

        // A list of keys compiled (any number, any length; empty keys left
        // out), null for an empty list
        SGCL_API tracked_ptr<Redact> compile_redact(const vector<string>& keys) noexcept;

        // Whether a list is default_redact()'s, as it gives it
        SGCL_API bool is_default_redact(const vector<string>& keys) noexcept;

        //----------------------------------------------------------------
        // Sampling: the first records of a (level, message) in a window,
        // then every then-th
        //----------------------------------------------------------------
        struct SampleCount {
            int64_t window = INT64_MIN;
            uint64_t count = 0;
        };

        struct alignas(config::cache_line_size) SampleSlot {
            static constexpr size_t Buckets = 256;

            SlotLock lock;
            SampleCount* counts = nullptr;   // Buckets of them, made at the slot's first record
            uint64_t dropped = 0;            // records left out in drop_window
            int64_t drop_window = INT64_MIN;
        };

        struct Sampler {
            Sampler(uint32_t f, uint32_t t, int64_t p) noexcept
            : first(f), then(t), per(p > 0 ? p : 1), slots(new SampleSlot[Slots]) {
            }

            Sampler(const Sampler&) = delete;
            Sampler& operator=(const Sampler&) = delete;

            SGCL_API ~Sampler();

            // Whether the record goes on; `report` the records left out in
            // the thread's last window, when this is the first record
            // after it
            SGCL_API bool admit(slog::level l, const char* msg, size_t n, int64_t ns, uint64_t& report) noexcept;

            const uint32_t first;
            const uint32_t then;
            const int64_t per;
            SampleSlot* slots;
        };

        //----------------------------------------------------------------
        // The logger's state
        //----------------------------------------------------------------
        struct LoggerState {
            // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
            static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
                static_assert(sizeof(LoggerState) == 152);
                static_assert(alignof(LoggerState) == 8);
                static_assert(offsetof(LoggerState, out) == 0);
                static_assert(offsetof(LoggerState, ctx) == 8);
                static_assert(offsetof(LoggerState, var) == 16);
                static_assert(offsetof(LoggerState, sampler) == 24);
                static_assert(offsetof(LoggerState, writer) == 32);
                static_assert(offsetof(LoggerState, custom) == 56);
                static_assert(offsetof(LoggerState, min) == 80);
                static_assert(offsetof(LoggerState, format) == 81);
                static_assert(offsetof(LoggerState, source) == 82);
                static_assert(offsetof(LoggerState, utc) == 83);
                static_assert(offsetof(LoggerState, buffered) == 84);
                static_assert(offsetof(LoggerState, color) == 85);
                static_assert(offsetof(LoggerState, fan) == 88);
                static_assert(offsetof(LoggerState, redact) == 112);
#pragma GCC diagnostic pop
            }
#endif
            // ABI layout end
            tracked_ptr<Output> out;
            tracked_ptr<Context> ctx;
            tracked_ptr<LevelVarState> var;
            tracked_ptr<Sampler> sampler;
            io::writer writer;            // text and JSON: what out writes to
            slog::handler custom;         // a handler of the program
            slog::level min = slog::level::info;
            Format format = Format::Text;
            bool source = false;
            bool utc = false;
            bool buffered = false;
            bool color = false;                         // text lines in colour (options::color, and the writer shows it)
            vector<tracked_ptr<LoggerState>> fan;       // a fanout's loggers (Format::Fan), each with its level and output
            tracked_ptr<Redact> redact;                 // options::redact compiled; null: nothing redacted
            function<decision<slog::attr>(const slog::attr_path&, const slog::attr&)> replace;   // options::replace_attr

            SGCL_INLINE_HOT ContextRules rules() const noexcept {
                return ContextRules{redact.get(), replace ? &replace : nullptr};
            }

            SGCL_INLINE_HOT bool enabled(slog::level l) const {
                if (format == Format::Fan) [[unlikely]] {
                    return fan_enabled(l);
                }
                const int least = var ? int(var->value.load(std::memory_order_relaxed)) : int(min);
                if (int(l) < least) {
                    return false;
                }
                return format != Format::Custom || out->custom.enabled(l);
            }

            SGCL_API bool fan_enabled(slog::level l) const;
        };

        // What a logger given an empty io::writer writes to: every write
        // fails, so its records are counted as lost and said once on
        // stderr, as a failed write's are
        struct NoWriter {
            using families = sgcl::families<io::family::writer>;

            SGCL_INLINE_HOT expected<size_t, io::error> write(span<const byte>) const noexcept {
                return unexpected(io::error(io::errc::closed, "write to an empty io::writer"));
            }
        };

        SGCL_API extern constinit NoWriter no_writer;

    }
}

namespace sgcl::inline v1::io::detail {
    // The library's writer of nothing lives for the life of the process: a
    // value made of it needs no owner (io/detail/bind.h)
    template<>
    inline constexpr bool ProcessLifetime<slog::detail::NoWriter> = true;
}

namespace sgcl::inline v1::slog {
    namespace detail {
        SGCL_INLINE_HOT tracked_ptr<LoggerState> copy_state(const LoggerState& s) noexcept {
            return make_tracked<LoggerState>(s);
        }

        SGCL_INLINE_HOT void set_output(LoggerState& s) noexcept {
            if (s.format == Format::Custom || s.format == Format::Fan) {
                s.out = make_tracked<Output>(s.custom);
            } else {
                s.out = make_tracked<Output>(s.format, s.writer, s.buffered);
            }
        }

        SGCL_INLINE_HOT tracked_ptr<LoggerState> default_state() noexcept {
            auto s = make_tracked<LoggerState>();
            s->writer = io::writer(io::stderr);
            s->redact = default_redact_state();
            set_output(*s);
            return s;
        }

        // The local offset of a second, remembered for the second: the
        // zone's rules are looked up once a second on each thread
        SGCL_API int32_t local_offset(int64_t ns) noexcept;

        // The line a record is made in: the thread's, grown to the record
        // and given back after one past 64 KiB (Lines::release_large);
        // plain memory, no tracked word (condition 2 of the auditor). A record made while one is being made on the same
        // thread (a to_text that logs) gets lines of its own, and so does a
        // record made after the thread's Scratch is gone: exit() destroys
        // the main thread's thread_locals before it runs the atexit
        // functions and the statics' destructors (macOS, glibc), where a record
        // may still come (the collector's lines drained at exit, a record
        // from a static's destructor); the flag outlives it, it has no
        // destructor
        SGCL_API bool& scratch_gone() noexcept;

        struct Scratch {
            Lines lines;
            bool busy = false;

            Scratch() noexcept = default;
            Scratch(const Scratch&) = delete;
            Scratch& operator=(const Scratch&) = delete;

            SGCL_INLINE_HOT ~Scratch() {
                scratch_gone() = true;
            }
        };

        // The thread's Scratch; null once it is gone
        SGCL_API Scratch* scratch() noexcept;

        SGCL_API void source_text(Lines& w, const source_location& where) noexcept;

        SGCL_API void colorize_text(Lines& w, slog::level l) noexcept;

        SGCL_API void render_text(Lines& w, const LoggerState& st, slog::level l, const message& m, int64_t ns, int32_t offset, const Attr* a, size_t n, const Context* task = nullptr);

        SGCL_API void render_json(Lines& w, const LoggerState& st, slog::level l, const message& m, int64_t ns, int32_t offset, const Attr* a, size_t n, const Context* task = nullptr);

        SGCL_API void emit(const LoggerState& st, slog::level l, const message& m, const Attr* a, size_t n, bool sample = true);

        // r to the logger's handler of the program: as it is when nothing in
        // it is redacted or touched by the hook and the look reached all of
        // it (the stack's net, DESIGN 1622), else a copy with both done,
        // valid for the call as r is; with a hook, a record whose reading runs
        // the program's code (reads_plain false for a value of it, or a value
        // that writes itself) is copied first and the hook given the copy
        // (src/slog/redact.cpp)
        SGCL_API void handle_applied(const record& r, const LoggerState& st);

        // The copies handle_applied made (the tests: an untouched record is
        // passed on as it is)
        SGCL_API extern std::atomic<uint64_t> rules_copies;

        //----------------------------------------------------------------
        // The attributes of a task (with_context)
        //----------------------------------------------------------------
        // A context of one level, in a task_local: what with_context set
        // for the task and the tasks it starts, rendered once there
        SGCL_API extern constinit async::task_local<tracked_ptr<Context>> task_context;

        // The task's context now: null outside a task and in a task that
        // has none (one load of the frame and a walk of its few nodes)
        SGCL_INLINE_HOT const Context* task_context_now() noexcept {
            const async::detail::TaskLocals* n = async::detail::find_task_local(&task_context);
            return n ? static_cast<const async::detail::TaskLocalValue<tracked_ptr<Context>>*>(n)->value.get() : nullptr;
        }

        //----------------------------------------------------------------
        // Colour of a text line (options::color)
        //----------------------------------------------------------------
        // The line as written, coloured afterwards: each key and its "="
        // dim, the level's value in the level's colour (DEBUG bright black,
        // INFO green, WARN yellow, ERROR and above red, bold), the time
        // dim. A key or a value in quotes is read to its closing quote, an
        // escaped quote inside; the line is SGR, nothing else changed
        SGCL_API void colorize_text(Lines& w, slog::level l) noexcept;

        // The line of the records a sampler left out, before the first
        // record after their window
        SGCL_INLINE_HOT void report_sampled(const LoggerState& st, uint64_t count) {
            Pack<char[6], uint64_t> pack("count", count);
            message m("records sampled out");
            emit(st, slog::level::warn, m, pack.attrs, 1, false);
        }

        SGCL_API SGCL_NOINLINE void emit(const LoggerState& st, slog::level l, const message& m, const Attr* a, size_t n, bool sample);
    }

    // The keys whose values a logger writes as [REDACTED] by default
    // (options::redact): the OWASP Logging Cheat Sheet's secrets — password,
    // passwd, secret, token, api_key, apikey, authorization, cookie,
    // set-cookie, private_key, client_secret, access_token, refresh_token
    SGCL_API vector<string> default_redact();

    // The keys of the record's own fields, as options::replace_attr sees
    // them (Go's slog.TimeKey, LevelKey, MessageKey, SourceKey)
    inline constexpr const char* time_key = "time";
    inline constexpr const char* level_key = "level";
    inline constexpr const char* message_key = "msg";
    inline constexpr const char* source_key = "source";

    // What a logger is made with (slog.HandlerOptions and the choice of
    // handler): text lines on io::stderr at info, in the local time, by
    // default. A plain struct, filled by designated initializers:
    //
    //     slog::logger log(slog::options{.out = file, .level = slog::level::debug, .json = true});
    struct options {
        io::writer out = io::writer(io::stderr);   // where the text or JSON lines go
        slog::handler handler;                     // the records to a handler of the program instead, when set
        slog::level level = slog::level::info;     // the least level written
        optional<slog::level_var> level_var;       // the least level read from it at every record, in place of level
        bool json = false;                         // JSON lines (slog.JSONHandler), text lines otherwise (slog.TextHandler)
        bool source = false;                       // where the call is, file:line, as `source` (slog's AddSource)
        bool utc = false;                          // the time in UTC, not the local zone
        // Text lines in colour, the time and the keys dim and the level in
        // its colour, when the writer is a terminal that shows colour and
        // the environment allows it (io::terminal_colors: NO_COLOR,
        // FORCE_COLOR, TERM); plain text otherwise, and always for JSON
        bool color = false;
        // Lines gathered per worker and written a batch at a time (32 KB):
        // when the batch is full, at a record of warn and up, when the
        // worker goes to sleep, at flush() and at exit. The order across
        // workers is kept only within each worker; every line has its
        // time. For a writer that must not take writes from many threads
        // (a buffered_writer), and where many lines a second go to a file
        bool buffered = false;
        // Of the records of one level and message in each span of
        // sample_per (zero: no sampling), the first sample_first and then
        // every sample_then-th (0: none more); counted per worker, without
        // a lock between them. The records left out are said once, in a
        // line before the first record after their span:
        // level=WARN msg="records sampled out" count=N
        uint32_t sample_first = 0;
        uint32_t sample_then = 0;
        sgcl::duration sample_per = {};
        // Keys whose values are written as [REDACTED], compared without
        // case, at any depth (a group's attributes, a described type's
        // fields, a view's entries, with()'s and with_context's): the
        // default list (default_redact()); empty: nothing redacted by key.
        // Inside a container value (a container, a variant or a document
        // held by a described type's field, a view's entry or another
        // container) and inside an encoding::json given as an attribute's
        // own value (its compact text, made when written) the look covers
        // a map's keys, the fields of a described type held in it and a
        // document's member names (encoding::json, a type with to_json):
        // the value under a key on the list is written as [REDACTED], by
        // the text and JSON writers, in with()'s copies, and when a handler
        // reads the value (text(), json(), as_string(), as_group(), a
        // clone(): the program's handler and hook, memory, syslog, journald,
        // os_log), at the cost of the look only when a list is set (a
        // document's members once each; one with a name on the list copied
        // with the mark: DESIGN 1005). Not covered: keys inside a value's
        // own text (a string, a type with to_text or to_string other than
        // encoding::json). A group, a described type or a view under such a
        // key is written whole as [REDACTED] (its fields never looked at); a
        // logger's own group(name) is a prefix, not a value: its name is not
        // checked.
        // Any number of keys, of any length. with_context's attributes are
        // written with the default list whatever a logger's (a logger of
        // another list writes them again for each record)
        vector<string> redact = default_redact();
        // Each attribute (a group's attributes one by one, never the group;
        // on a text or JSON writer also time, level, msg and source under
        // their keys, as Go's ReplaceAttr — a handler of the program gets
        // the record's own fields as they are and applies its own rules to
        // them), after redact: the hook sees [REDACTED] as the value of an
        // attribute whose key is on the list (a group under such a key: one
        // attribute, [REDACTED]), never the secret; a container or a document
        // in its value reads with the list's look, and an attribute made of
        // the record's values (slog::attr(key, a.value()), a group of them,
        // replace(a)) is copied with it (DESIGN 1005). allow keeps it, deny drops it, replace writes
        // the decision's attribute instead (a new key, a new value, a group
        // in its place; redacted again by key; never given to the hook
        // again). `groups` is a view of the
        // writing's own stack: kept by nothing past the call. Called on the
        // thread that logs, for every attribute of every record that passes
        // the level (a with()'s once, when it is made): return quickly,
        // never block. An exception from it: the attribute written as it is
        // and the exception's text added under "!replace_attr" (a log call
        // never throws because of a hook)
        function<decision<slog::attr>(const slog::attr_path& groups, const slog::attr& a)> replace_attr;
    };

    namespace detail {
        logger buffered_copy(const logger& l) noexcept;
    }

    // A logger (slog.Logger): what a record is written as — text or JSON
    // on a writer, or a handler of the program — from which level, with
    // which attributes of its own. A handle of one word: the copies and
    // the loggers made from one by with() and group() share its output
    // and its batches.
    //
    //     slog::logger log(io::stdout, slog::level::debug);
    //     auto api = log.with("service", "api");   // log as it was
    //     api.info("started", "port", 8080);
    class logger {
    public:
        // Text lines on io::stderr, level info, the local time
        SGCL_INLINE_HOT logger() noexcept
        : _s(detail::default_state()) {
        }

        SGCL_API explicit logger(const options& o) noexcept;

        // Text lines on out from level l
        SGCL_INLINE_HOT explicit logger(const io::writer& out, slog::level l = slog::level::info) noexcept
        : logger(options{.out = out, .level = l}) {
        }

        // The records to a handler of the program, from level l
        SGCL_INLINE_HOT explicit logger(const slog::handler& h, slog::level l = slog::level::info) noexcept
        : logger(options{.handler = h, .level = l}) {
        }

        // A logger that writes these attributes in every record (slog's
        // With), rendered once, now
        template<class... A>
        SGCL_INLINE_HOT logger with(const A&... kv) const {
            if (_s->format == detail::Format::Fan) [[unlikely]] {   // each logger of a fanout with them
                auto s = detail::copy_state(*_s);
                for (auto& f : s->fan) {
                    f = logger(f).with(kv...)._s;
                }
                return logger(std::move(s));
            }
            detail::Pack<A...> pack(kv...);
            auto s = detail::copy_state(*_s);
            s->ctx = detail::context_with(_s->ctx.get(), pack.attrs, pack.Count, _s->rules());
            return logger(std::move(s));
        }

        // A logger whose later attributes, its with()'s and its records',
        // are in a group of this name (slog's WithGroup); an empty name
        // is no group. The name is kept (copied into the logger's context)
        SGCL_INLINE_HOT logger group(const string& name) const noexcept {
            if (_s->format == detail::Format::Fan) [[unlikely]] {
                auto s = detail::copy_state(*_s);
                for (auto& f : s->fan) {
                    f = logger(f).group(name)._s;
                }
                return logger(std::move(s));
            }
            auto s = detail::copy_state(*_s);
            if (!name.empty()) {
                s->ctx = detail::context_group(_s->ctx.get(), name.data(), name.size(), _s->rules());
            }
            return logger(std::move(s));
        }

        // The verbs: a record of the message and the attributes, written
        // now. A text argument is read where it lies, never copied: the
        // arguments stay alive and unchanged by the code the call runs (a
        // getter, a hook). A value of the program the call's own code
        // changes while it is written (slog::value) is written as
        // "!ERROR:slog: the program's code changed the value while it was
        // written", an inline group's attribute keyed "!ERROR"; nothing is
        // thrown. Its limits are slog::value's (record.h)
        template<class... A>
        SGCL_INLINE_HOT void debug(message m, const A&... kv) const {
            _log(slog::level::debug, m, kv...);
        }

        template<class... A>
        SGCL_INLINE_HOT void info(message m, const A&... kv) const {
            _log(slog::level::info, m, kv...);
        }

        template<class... A>
        SGCL_INLINE_HOT void warn(message m, const A&... kv) const {
            _log(slog::level::warn, m, kv...);
        }

        template<class... A>
        SGCL_INLINE_HOT void error(message m, const A&... kv) const {
            _log(slog::level::error, m, kv...);
        }

        template<class... A>
        SGCL_INLINE_HOT void log(slog::level l, message m, const A&... kv) const {
            _log(l, m, kv...);
        }

        // Whether a record of level l is written: for an argument that
        // costs to compute, if (log.enabled(slog::level::debug)) ...
        SGCL_INLINE_HOT bool enabled(slog::level l) const {
            return _s->enabled(l);
        }

        // The batches written now (a buffered logger)
        SGCL_INLINE_HOT void flush() const {
            detail::drain_collector_if_pending();
            for (const auto& f : _s->fan) {
                logger(f).flush();
            }
            _s->out->flush();
        }

        // The records whose write failed (of every logger of a fanout)
        SGCL_INLINE_HOT uint64_t dropped() const noexcept {
            uint64_t n = _s->out->dropped.load(std::memory_order_relaxed);
            for (const auto& f : _s->fan) {
                n += logger(f).dropped();
            }
            return n;
        }

    private:
        friend struct detail::Access;
        friend struct sgcl::detail::HandleWord;
        friend logger detail::buffered_copy(const logger& l) noexcept;
        friend logger fanout(const vector<logger>& loggers) noexcept;

        SGCL_INLINE_HOT explicit logger(tracked_ptr<detail::LoggerState> s) noexcept
        : _s(std::move(s)) {
        }

        SGCL_INLINE_HOT logger(sgcl::detail::FromWord, const tracked_ptr<detail::LoggerState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::LoggerState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::LoggerState>& _handle_word() const noexcept {
            return _s;
        }

        template<class... A>
        SGCL_INLINE_HOT void _log(slog::level l, const message& m, const A&... kv) const {
            const detail::LoggerState& s = *_s;
            if (!s.enabled(l)) {
                return;
            }
            detail::Pack<A...> pack(kv...);
            detail::emit(s, l, m, pack.attrs, pack.Count);
        }

        tracked_ptr<detail::LoggerState> _s;
    };

    namespace detail {
        // The logger as it is, its lines gathered per worker (options::
        // buffered): the server's access log over the default logger
        SGCL_INLINE_HOT logger buffered_copy(const logger& l) noexcept {
            auto s = copy_state(*l._s);
            s->buffered = true;
            if (s->format != Format::Custom) {
                set_output(*s);
            }
            return logger(std::move(s));
        }

        // The default logger: a handle in an atomic of its word
        // (core/atomic.h over handle_word.h), kept by a box made once
        // and never destroyed: a record may come from a static's
        // destructor, after a static box would be gone
        SGCL_API sgcl::atomic<logger>& default_word() noexcept;
    }

    // The logger the free functions write through: text on io::stderr at
    // info, until set_default. A copy: it shares its output
    SGCL_INLINE_HOT logger default_logger() noexcept {
        return detail::default_word().load(std::memory_order_acquire);
    }

    // The default logger from now on, for every thread; atomic
    SGCL_INLINE_HOT void set_default(const logger& l) noexcept {
        detail::default_word().store(l, std::memory_order_release);
    }

    // One logger over several (Go 1.26's slog.NewMultiHandler): a record
    // goes to each logger whose level takes it, written by it as it writes
    // (its output, text or JSON, its own with() attributes); with() and
    // group() of the fanout are each logger's. JSON to a file at debug and
    // text on the console at warn:
    //
    //     slog::logger log = slog::fanout({slog::logger(slog::options{.out = file, .level = slog::level::debug, .json = true}),
    //                                      slog::logger(io::stderr, slog::level::warn)});
    SGCL_API logger fanout(const vector<logger>& loggers) noexcept;

    // The attributes every record logged in this task from now on gets,
    // and in every task it starts from then (Java's MDC, .NET's logging
    // scopes, a Go handler reading its context): a request's id set once
    // at its start is in the lines of everything its handler logs.
    // `co_await slog::with_context("request_id", id);` — a task_local of
    // the async module, so a child's are the child's and the parent keeps
    // its own; a second call adds to what the task has. They come after
    // the message, before the logger's own attributes, at the top level
    // (outside the logger's groups); a handler of the program gets them
    // first in the record's attributes. Outside a task nothing is set
    template<class... A>
    [[nodiscard]] SGCL_INLINE_HOT auto with_context(const A&... kv) {
        detail::Pack<A...> pack(kv...);
        tracked_ptr<detail::Context> c = detail::context_with(detail::task_context_now(), pack.attrs, pack.Count, detail::ContextRules{detail::default_redact_address(), nullptr});
        return detail::task_context.set(std::move(c));
    }

    template<class... A>
    SGCL_INLINE_HOT void debug(message m, const A&... kv) {
        default_logger().debug(m, kv...);
    }

    template<class... A>
    SGCL_INLINE_HOT void info(message m, const A&... kv) {
        default_logger().info(m, kv...);
    }

    template<class... A>
    SGCL_INLINE_HOT void warn(message m, const A&... kv) {
        default_logger().warn(m, kv...);
    }

    template<class... A>
    SGCL_INLINE_HOT void error(message m, const A&... kv) {
        default_logger().error(m, kv...);
    }
}
