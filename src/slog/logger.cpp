//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/slog/logger.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/task_local.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/writer.h>
#include <sgcl/slog/detail/output.h>
#include <sgcl/slog/detail/owned.h>
#include <sgcl/slog/detail/render.h>
#include <sgcl/slog/detail/text.h>
#include <sgcl/slog/detail/value.h>
#include <sgcl/slog/level.h>
#include <sgcl/slog/logger.h>
#include <sgcl/core/box.h>
#include <sgcl/io/style.h>
#include <sgcl/slog/record.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <source_location>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::slog {
    namespace detail {
        Sampler::~Sampler() {
            for (unsigned i = 0; i < Slots; ++i) {
                delete[] slots[i].counts;
            }
            delete[] slots;
        }

        bool Sampler::admit(slog::level l, const char* msg, size_t n, int64_t ns, uint64_t& report) noexcept {
            const int64_t window = ns >= 0 ? ns / per : -((-ns + per - 1) / per);
            uint64_t h = 1469598103934665603ull ^ uint64_t(uint8_t(l));
            for (size_t i = 0; i < n; ++i) {
                h = (h ^ uint8_t(msg[i])) * 1099511628211ull;
            }
            SampleSlot& s = slots[Scheduler::worker_index()];
            s.lock.lock();
            if (!s.counts) [[unlikely]] {
                s.counts = new (std::nothrow) SampleCount[SampleSlot::Buckets];
                if (!s.counts) {
                    s.lock.unlock();
                    return true;
                }
            }
            if (s.dropped && s.drop_window != window) {
                report = s.dropped;
                s.dropped = 0;
            }
            SampleCount& c = s.counts[h % SampleSlot::Buckets];
            if (c.window != window) {
                c.window = window;
                c.count = 0;
            }
            const uint64_t k = ++c.count;
            const bool in = k <= first || (then && (k - first) % then == 0);
            if (!in) {
                if (s.drop_window != window) {
                    s.drop_window = window;
                }
                ++s.dropped;
            }
            s.lock.unlock();
            return in;
        }

        constinit NoWriter no_writer;

        int32_t local_offset(int64_t ns) noexcept {
            struct Cache {
                int64_t second = INT64_MIN;
                int32_t offset = 0;
            };
            thread_local Cache cache;
            const int64_t s = floor_div(ns, 1000000000);
            if (s != cache.second) {
                cache.offset = time::detail::ZoneAccess::offset_at(time::detail::local_data(), s);
                cache.second = s;
            }
            return cache.offset;
        }

        Scratch* scratch() noexcept {
            if (scratch_gone()) [[unlikely]] {
                return nullptr;
            }
            thread_local Scratch s;
            return &s;
        }

        void source_text(Lines& w, const std::source_location& where) noexcept {
            Buf& t = w.tmp;
            t.clear();
            t.put(where.file_name());
            t.put(':');
            put_uint(t, where.line());
            text_string(w.line, t.data(), t.size());
        }

        SGCL_INLINE_HOT void json_tail(Lines& w, const LoggerState& st, const Attr* a, size_t n, bool first);

        namespace {
            // One of the record's own fields (time, level, source, msg)
            // through the hook: written as the handler writes it when
            // allowed, left out when denied, the hook's attribute in its
            // place when replaced (written without the hook, redacted by
            // its key), written with what the hook threw beside it
            template<class Native, class AsAttr>
            void own_field(Lines& w, const Attr& field, Native&& native, AsAttr&& as_attr) {
                HookOutcome o = call_hook(w, field);
                const void* hook = w.hook;
                switch (o.k) {
                    case HookOutcome::kind::allow:
                        native();
                        return;
                    case HookOutcome::kind::deny:
                        return;
                    case HookOutcome::kind::replace:
                        w.hook = nullptr;
                        as_attr(*o.replacement);
                        w.hook = hook;
                        return;
                    case HookOutcome::kind::threw: {
                        native();
                        Attr e;
                        e.key = "!replace_attr";
                        e.key_n = 13;
                        set_string(e.value, o.error.data(), o.error.size());
                        w.hook = nullptr;
                        as_attr(e);
                        w.hook = hook;
                        return;
                    }
                }
            }

            Attr time_attr(int64_t ns, int32_t offset) noexcept {
                Attr t;
                t.key = slog::time_key;
                t.key_n = 4;
                t.value.kind = Kind::Time;
                t.value.ns = ns;
                t.value.offset = offset;
                return t;
            }

            Attr string_attr(const char* key, size_t key_n, const char* p, size_t n) noexcept {
                Attr a;
                a.key = key;
                a.key_n = key_n;
                set_string(a.value, p, n);
                return a;
            }

            // The logger's groups as the hook's path of the call's attributes
            void context_groups(Lines& w, const Context* c) {
                w.groups->clear();
                if (c) {
                    for (size_t k = 1; k < c->levels.size(); ++k) {
                        w.groups->push_back(GroupName{c->levels[k].name, c->levels[k].name_n});
                    }
                }
            }
        }

        // render_text with options::replace_attr: each field through the hook
        void render_text_hooked(Lines& w, const LoggerState& st, slog::level l, const message& m, int64_t ns, int32_t offset, const Attr* a, size_t n,
                                const Context* task) {
            Buf& b = w.line;
            std::vector<GroupName> groups;   // the hook's path
            w.hook = &st.replace;
            w.groups = &groups;
            w.prefix.clear();
            auto as_attr = [&](const Attr& x) { text_attr(w, x, Tail{}); };
            own_field(w, time_attr(ns, offset), [&] {
                char* o = b.reserve(6 + TimeTextSize);
                std::memcpy(o, " time=", 6);
                b.commit(6 + time_text(o + 6, ns, offset));
            }, as_attr);
            char lt[16];
            const size_t ln = level_text(lt, l);
            own_field(w, string_attr(slog::level_key, 5, lt, ln), [&] {
                b.put(" level=", 7);
                b.put(lt, ln);
            }, as_attr);
            if (st.source) {
                Buf where;
                where.put(m.where().file_name());
                where.put(':');
                put_uint(where, m.where().line());
                own_field(w, string_attr(slog::source_key, 6, where.data(), where.size()), [&] {
                    b.put(" source=", 8);
                    source_text(w, m.where());
                }, as_attr);
            }
            own_field(w, string_attr(slog::message_key, 3, Access::text(m), Access::size(m)), [&] {
                b.put(" msg=", 5);
                text_string(b, Access::text(m), Access::size(m));
            }, as_attr);
            if (task) {
                text_attrs(w, task->levels.front().a, task->levels.front().n);   // through the hook, each record
            }
            if (st.ctx) {
                b.put(st.ctx->pre_text);
                w.prefix.put(st.ctx->prefix_text);
            }
            context_groups(w, st.ctx.get());
            text_attrs(w, a, n);
            w.groups = nullptr;
            w.hook = nullptr;
            if (b.size() && b.data()[0] == ' ') {
                w.tmp.clear();
                w.tmp.put(b.data() + 1, b.size() - 1);
                b.clear();
                b.put(w.tmp.data(), w.tmp.size());
            }
            b.put('\n');
            if (st.color) {
                colorize_text(w, l);
            }
        }

        // render_json with options::replace_attr
        void render_json_hooked(Lines& w, const LoggerState& st, slog::level l, const message& m, int64_t ns, int32_t offset, const Attr* a, size_t n,
                                const Context* task) {
            Buf& b = w.line;
            std::vector<GroupName> groups;   // the hook's path
            w.hook = &st.replace;
            w.groups = &groups;
            b.put('{');
            bool first = true;
            auto comma = [&] {
                if (!first) {
                    b.put(',');
                }
                first = false;
            };
            auto as_attr = [&](const Attr& x) { json_attr(w, x, first, Tail{}); };
            own_field(w, time_attr(ns, offset), [&] {
                comma();
                char* o = b.reserve(9 + TimeTextSize);
                std::memcpy(o, "\"time\":\"", 8);
                size_t k = 8 + time_json(o + 8, ns, offset);
                o[k++] = '"';
                b.commit(k);
            }, as_attr);
            char lt[16];
            const size_t ln = level_text(lt, l);
            own_field(w, string_attr(slog::level_key, 5, lt, ln), [&] {
                comma();
                b.put("\"level\":", 8);
                json_string(b, lt, ln);
            }, as_attr);
            if (st.source) {
                Buf where;
                where.put(m.where().file_name());
                where.put(':');
                put_uint(where, m.where().line());
                own_field(w, string_attr(slog::source_key, 6, where.data(), where.size()), [&] {
                    comma();
                    const std::source_location& s = m.where();
                    b.put("\"source\":{", 10);
                    bool f = true;
                    const size_t fn = std::strlen(s.function_name());
                    if (fn) {
                        b.put("\"function\":", 11);
                        json_string(b, s.function_name(), fn);
                        f = false;
                    }
                    const size_t file = std::strlen(s.file_name());
                    if (file) {
                        if (!f) {
                            b.put(',');
                        }
                        b.put("\"file\":", 7);
                        json_string(b, s.file_name(), file);
                        f = false;
                    }
                    if (s.line()) {
                        if (!f) {
                            b.put(',');
                        }
                        b.put("\"line\":", 7);
                        put_uint(b, s.line());
                    }
                    b.put('}');
                }, as_attr);
            }
            own_field(w, string_attr(slog::message_key, 3, Access::text(m), Access::size(m)), [&] {
                comma();
                b.put("\"msg\":", 6);
                json_string(b, Access::text(m), Access::size(m));
            }, as_attr);
            if (task) {
                json_attrs(w, task->levels.front().a, task->levels.front().n, first);
            }
            context_groups(w, st.ctx.get());
            json_tail(w, st, a, n, first);
            w.groups = nullptr;
            w.hook = nullptr;
        }

        void render_text(Lines& w, const LoggerState& st, slog::level l, const message& m, int64_t ns, int32_t offset, const Attr* a, size_t n, const Context* task) {
            w.redact = st.redact.get();
            w.hook = nullptr;
            if (st.replace) [[unlikely]] {
                render_text_hooked(w, st, l, m, ns, offset, a, n, task);
                return;
            }
            Buf& b = w.line;
            char* o = b.reserve(5 + TimeTextSize + 7 + 16);
            std::memcpy(o, "time=", 5);
            size_t k = 5 + time_text(o + 5, ns, offset);
            std::memcpy(o + k, " level=", 7);
            k += 7;
            k += level_text(o + k, l);
            b.commit(k);
            if (st.source) {
                b.put(" source=", 8);
                source_text(w, m.where());
            }
            b.put(" msg=", 5);
            text_string(b, Access::text(m), Access::size(m));
            w.prefix.clear();
            if (task) {
                // the task's attributes (with_context), before the logger's
                // own: written with the default redaction once; a logger of
                // another writes them again
                if (w.redact == default_redact_address()) [[likely]] {
                    b.put(task->pre_text);
                } else {
                    text_attrs(w, task->levels.front().a, task->levels.front().n);
                }
            }
            if (st.ctx) {
                b.put(st.ctx->pre_text);
                w.prefix.put(st.ctx->prefix_text);
            }
            text_attrs(w, a, n);
            b.put('\n');
            if (st.color) {
                colorize_text(w, l);
            }
        }

        void render_json(Lines& w, const LoggerState& st, slog::level l, const message& m, int64_t ns, int32_t offset, const Attr* a, size_t n, const Context* task) {
            w.redact = st.redact.get();
            w.hook = nullptr;
            if (st.replace) [[unlikely]] {
                render_json_hooked(w, st, l, m, ns, offset, a, n, task);
                return;
            }
            Buf& b = w.line;
            char* o = b.reserve(9 + TimeTextSize + 12 + 16);
            std::memcpy(o, "{\"time\":\"", 9);
            size_t k = 9 + time_json(o + 9, ns, offset);
            std::memcpy(o + k, "\",\"level\":\"", 11);
            k += 11;
            k += level_text(o + k, l);
            o[k++] = '"';
            b.commit(k);
            if (st.source) {
                const std::source_location& s = m.where();
                b.put(",\"source\":{", 11);
                bool first = true;
                const size_t fn = std::strlen(s.function_name());
                if (fn) {
                    b.put("\"function\":", 11);
                    json_string(b, s.function_name(), fn);
                    first = false;
                }
                const size_t file = std::strlen(s.file_name());
                if (file) {
                    if (!first) {
                        b.put(',');
                    }
                    b.put("\"file\":", 7);
                    json_string(b, s.file_name(), file);
                    first = false;
                }
                if (s.line()) {
                    if (!first) {
                        b.put(',');
                    }
                    b.put("\"line\":", 7);
                    put_uint(b, s.line());
                }
                b.put('}');
            }
            b.put(",\"msg\":", 7);
            json_string(b, Access::text(m), Access::size(m));
            if (task) {
                if (w.redact == default_redact_address()) [[likely]] {
                    b.put(task->pre_json);   // at the top, before the logger's groups
                } else {
                    bool f = false;
                    json_attrs(w, task->levels.front().a, task->levels.front().n, f);
                }
            }
            json_tail(w, st, a, n, false);
        }

        SGCL_INLINE_HOT void json_tail(Lines& w, const LoggerState& st, const Attr* a, size_t n, bool first) {
            Buf& b = w.line;
            size_t opened = 0;
            const Context* c = st.ctx.get();
            if (c) {
                std::string_view pre = c->pre_json;
                if (first && !pre.empty() && pre.front() == ',') {
                    pre.remove_prefix(1);   // nothing before it at the top (the hook dropped the record's own fields)
                }
                b.put(pre);
                opened = c->opened;
                if (!c->pre_json.empty()) {
                    first = c->json_open;
                }
            }
            if (n) {
                const size_t mark = b.size();
                bool f = first;
                const size_t groups = c ? c->levels.size() - 1 : 0;
                for (size_t j = opened + 1; j <= groups; ++j) {
                    if (!f) {
                        b.put(',');
                    }
                    json_string(b, c->levels[j].name, c->levels[j].name_n);
                    b.put(":{", 2);
                    f = true;
                }
                if (json_attrs(w, a, n, f)) {
                    opened = groups;
                } else {
                    b.resize_down(mark);
                }
            }
            char* e = b.reserve(opened + 2);
            for (size_t i = 0; i < opened; ++i) {
                e[i] = '}';
            }
            e[opened] = '}';
            e[opened + 1] = '\n';
            b.commit(opened + 2);
        }

        constinit async::task_local<tracked_ptr<Context>> task_context;

        // A record for a handler of the program inside with_context: the
        // task's attributes before the logger's tree (the logger's level-0
        // list, which ends in the Splice or in the link to its first group;
        // a Splice alone without a context of the logger's), one list for
        // this record. Both contexts outlive the call (the task's is held
        // by the task, the logger's by its state), so the list points at
        // their copies: nothing is copied. A list of up to Inline
        // attributes is on this frame, a longer one in a managed buffer.
        // It made a Context a record: a copy of both contexts' attributes,
        // with its arena's block, its levels and the two renderings no
        // handler of the program reads (fix-slog-arena).
        SGCL_NOINLINE void handle_in_task(const LoggerState& st, RecordData& d, const Context& task, const Context* ctx, const Attr* a,
                                          size_t n) {
            static constexpr size_t Inline = 8;
            const ContextLevel& t = task.levels.front();
            Attr splice;
            splice.value.kind = Kind::Splice;
            const Attr* own = ctx ? ctx->tree : &splice;
            const size_t own_n = ctx ? ctx->tree_n : 1;
            const size_t total = t.n + own_n;
            alignas(Attr) unsigned char here[Inline * sizeof(Attr)];
            vector<Attr> more;
            Attr* list = reinterpret_cast<Attr*>(here);
            if (total > Inline) [[unlikely]] {
                more.resize(total);
                list = more.data();
            }
            for (size_t i = 0; i < t.n; ++i) {
                new (list + i) Attr(t.a[i]);
            }
            for (size_t i = 0; i < own_n; ++i) {
                new (list + t.n + i) Attr(own[i]);
            }
            d.attrs = list;
            d.n = total;
            d.tail = Tail{a, n, st.redact.get()};
            if (st.redact || st.replace) {
                handle_applied(Access::make(d), st);
                return;
            }
            st.out->custom.handle(Access::make(d));
        }

        void colorize_text(Lines& w, slog::level l) noexcept {
            Buf& line = w.line;
            Buf& out = w.tmp;
            out.clear();
            const char* p = line.data();
            const size_t n = line.size();
            const char* level_color = int(l) >= int(slog::level::error) ? "\x1b[1;31m"
                                    : int(l) >= int(slog::level::warn)  ? "\x1b[33m"
                                    : int(l) >= int(slog::level::info)  ? "\x1b[32m"
                                                                        : "\x1b[90m";
            size_t i = 0;
            auto token_end = [&](size_t at, bool key) {
                if (at < n && p[at] == '"') {
                    ++at;
                    while (at < n && p[at] != '"') {
                        at += p[at] == '\\' && at + 1 < n ? 2 : 1;
                    }
                    return at < n ? at + 1 : n;
                }
                while (at < n && p[at] != ' ' && p[at] != '\n' && !(key && p[at] == '=')) {
                    ++at;
                }
                return at;
            };
            while (i < n) {
                if (p[i] == ' ' || p[i] == '\n') {
                    out.put(p[i]);
                    ++i;
                    continue;
                }
                const size_t key_end = token_end(i, true);
                if (key_end >= n || p[key_end] != '=') {   // no key: as it is
                    out.put(p + i, key_end - i);
                    i = key_end;
                    continue;
                }
                const std::string_view key(p + i, key_end - i);
                const size_t value_end = token_end(key_end + 1, false);
                out.put("\x1b[2m", 4);
                out.put(p + i, key_end + 1 - i);
                out.put("\x1b[0m", 4);
                if (key == "level") {
                    out.put(level_color);
                    out.put(p + key_end + 1, value_end - key_end - 1);
                    out.put("\x1b[0m", 4);
                } else if (key == "time") {
                    out.put("\x1b[2m", 4);
                    out.put(p + key_end + 1, value_end - key_end - 1);
                    out.put("\x1b[0m", 4);
                } else {
                    out.put(p + key_end + 1, value_end - key_end - 1);
                }
                i = value_end;
            }
            line.clear();
            line.put(out.data(), out.size());
        }

        SGCL_NOINLINE void emit(const LoggerState& st, slog::level l, const message& m, const Attr* a, size_t n, bool sample) {
            if (st.format == Format::Fan) {   // each of a fanout's loggers by its own level
                for (const auto& f : st.fan) {
                    if (f->enabled(l)) {
                        emit(*f, l, m, a, n, sample);
                    }
                }
                return;
            }
            drain_collector_if_pending();   // the collector's lines first, when collector_log has some waiting
            const Context* task = task_context_now();
            const int64_t ns = time::detail::now_nanos();
            if (sample && st.sampler) {
                uint64_t report = 0;
                const bool in = st.sampler->admit(l, Access::text(m), Access::size(m), ns, report);
                if (report) {
                    report_sampled(st, report);
                }
                if (!in) {
                    return;
                }
            }
            const int32_t offset = st.utc ? 0 : local_offset(ns);
            if (st.format == Format::Custom) {
                const Context* ctx = st.ctx.get();
                RecordData d;
                d.ns = ns;
                d.offset = offset;
                d.utc = st.utc;
                d.has_source = st.source;
                d.lvl = l;
                d.msg = Access::text(m);
                d.msg_n = Access::size(m);
                d.where = m.where();
                if (task) {   // the task's attributes and the logger's in one list, for this record
                    handle_in_task(st, d, *task, ctx, a, n);
                    return;
                }
                // the redaction a handler's reads of a value look with (DESIGN 1005)
                d.tail.redact = st.redact.get();
                if (ctx) {
                    d.attrs = ctx->tree;
                    d.n = ctx->tree_n;
                    d.tail.a = a;
                    d.tail.n = n;
                } else {
                    d.attrs = a;
                    d.n = n;
                }
                if ((st.redact || st.replace) && (d.n || d.tail.n)) [[unlikely]] {
                    handle_applied(Access::make(d), st);
                    return;
                }
                st.out->custom.handle(Access::make(d));
                return;
            }
            Scratch* s = scratch();
            Lines own;
            const bool nested = !s || s->busy;
            Lines& w = nested ? own : s->lines;
            if (!nested) {
                s->busy = true;
            }
            struct Release {
                Scratch* s;
                bool nested;
                ~Release() {
                    if (!nested) {
                        s->lines.release_large();   // a large record's room not kept by the thread
                        s->busy = false;
                    }
                }
            } release{s, nested};
            w.line.clear();
            if (st.format == Format::Json) {
                render_json(w, st, l, m, ns, offset, a, n, task);
            } else {
                render_text(w, st, l, m, ns, offset, a, n, task);
            }
            st.out->write(st.out, w.line.data(), w.line.size(), l);
        }

        sgcl::atomic<logger>& default_word() noexcept {
            static box<sgcl::atomic<logger>>* word = new box<sgcl::atomic<logger>>();
            return **word;
        }
    }

    logger fanout(const vector<logger>& loggers) noexcept {
        auto s = make_tracked<detail::LoggerState>();
        s->format = detail::Format::Fan;
        for (const logger& l : loggers) {
            s->fan.push_back(l._s);
        }
        detail::set_output(*s);
        return logger(std::move(s));
    }
}

namespace sgcl::inline v1::slog {
    namespace detail {
        void build_context(Context& c, const ContextRules& rules) noexcept {
            const size_t g = c.levels.size() - 1;
            Attr* below = nullptr;
            size_t below_n = 0;
            for (size_t k = g + 1; k-- > 0;) {
                const ContextLevel& l = c.levels[k];
                Attr* list = c.arena.attrs(l.n + 1);
                for (size_t i = 0; i < l.n; ++i) {
                    list[i] = l.a[i];
                }
                Attr& last = list[l.n];
                if (k == g) {
                    last.value.kind = Kind::Splice;
                } else {
                    const ContextLevel& next = c.levels[k + 1];
                    last.key = next.name;
                    last.key_n = next.name_n;
                    last.value.kind = Kind::Group;
                    last.value.g = below;
                    last.value.count = uint32_t(below_n);
                }
                below = list;
                below_n = l.n + 1;
            }
            c.tree = below;
            c.tree_n = below_n;

            Lines w;      // the text, and the prefix of the groups
            Lines j;      // the JSON
            std::vector<GroupName> wg, jg;   // the hook's paths
            w.redact = j.redact = rules.redact;
            w.hook = j.hook = rules.hook;
            w.groups = &wg;
            j.groups = &jg;
            bool first = false;   // after "msg": a comma first
            c.opened = 0;
            for (size_t k = 0; k <= g; ++k) {
                const ContextLevel& l = c.levels[k];
                if (k) {
                    w.prefix.put(l.name, l.name_n);
                    w.prefix.put('.');
                    if (rules.hook) {
                        wg.push_back(GroupName{l.name, l.name_n});
                        jg.push_back(GroupName{l.name, l.name_n});
                    }
                }
                text_attrs(w, l.a, l.n);
                // JSON: the groups not yet opened, opened only when the
                // level writes something (slog's withAttrs)
                const size_t mark = j.line.size();
                bool f = first;
                for (size_t i = c.opened + 1; i <= k; ++i) {
                    if (!f) {
                        j.line.put(',');
                    }
                    json_string(j.line, c.levels[i].name, c.levels[i].name_n);
                    j.line.put(":{", 2);
                    f = true;
                }
                if (json_attrs(j, l.a, l.n, f)) {
                    c.opened = k;
                    first = f;
                } else {
                    j.line.resize_down(mark);
                }
            }
            c.pre_text.assign(w.line.data(), w.line.size());
            c.prefix_text.assign(w.prefix.data(), w.prefix.size());
            c.pre_json.assign(j.line.data(), j.line.size());
            c.json_open = first;
        }

        void copy_levels(Context& c, const Context* old, Lines& w) noexcept {
            if (!old) {
                c.levels.push_back(ContextLevel{});
                return;
            }
            for (const ContextLevel& l : old->levels) {
                ContextLevel k;
                k.name = c.arena.copy(l.name, l.name_n);
                k.name_n = l.name_n;
                k.a = copy_list(c.arena, w, l.a, l.n);
                k.n = l.n;
                c.levels.push_back(k);
            }
        }

        tracked_ptr<Context> context_with(const Context* old, const Attr* a, size_t n, const ContextRules& rules) {
            auto c = make_tracked<Context>();
            Lines w;
            w.redact = rules.redact;   // a container's text and JSON copied with the look at its keys (DESIGN 1005)
            const WalkChains chains;   // a log call inside another's walk looks at none of its optionals (DESIGN 1522, N2)
            copy_levels(*c, old, w);
            ContextLevel& last = c->levels.back();
            Attr* both = c->arena.attrs(last.n + n);
            for (size_t i = 0; i < last.n; ++i) {
                both[i] = last.a[i];
            }
            for (size_t i = 0; i < n; ++i) {
                copy_attr(c->arena, w, a[i], both[last.n + i], Tail{}, 0);
            }
            last.a = both;
            last.n += n;
            build_context(*c, rules);
            return c;
        }

        tracked_ptr<Context> context_group(const Context* old, const char* name, size_t name_n, const ContextRules& rules) noexcept {
            auto c = make_tracked<Context>();
            Lines w;
            copy_levels(*c, old, w);
            ContextLevel k;
            k.name = c->arena.copy(name, name_n);
            k.name_n = name_n;
            c->levels.push_back(k);
            build_context(*c, rules);
            return c;
        }

        bool LoggerState::fan_enabled(slog::level l) const {
            for (const auto& f : fan) {
                if (f->enabled(l)) {
                    return true;
                }
            }
            return false;
        }

        bool& scratch_gone() noexcept {
            thread_local bool gone = false;
            return gone;
        }
    }

    logger::logger(const options& o) noexcept
    : _s(make_tracked<detail::LoggerState>()) {
        detail::LoggerState& s = *_s;
        s.redact = detail::is_default_redact(o.redact) ? detail::default_redact_state() : detail::compile_redact(o.redact);
        s.replace = o.replace_attr;
        s.min = o.level;
        if (o.level_var) {
            s.var = detail::Access::state(*o.level_var);
        }
        s.source = o.source;
        s.utc = o.utc;
        s.buffered = o.buffered;
        s.color = o.color && !o.json && !o.handler && o.out && io::terminal_colors(o.out.fd()) != io::color_support::none;
        if (o.sample_per.nanoseconds() > 0) {
            s.sampler = make_tracked<detail::Sampler>(o.sample_first, o.sample_then, o.sample_per.nanoseconds());
        }
        if (o.handler) {
            s.format = detail::Format::Custom;
            s.custom = o.handler;
        } else {
            s.format = o.json ? detail::Format::Json : detail::Format::Text;
            s.writer = o.out ? o.out : io::writer(detail::no_writer);
        }
        detail::set_output(s);
    }
}
