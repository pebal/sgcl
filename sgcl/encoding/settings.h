//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/channel.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/expected.h>
#include <sgcl/encoding/dotenv.h>
#include <sgcl/encoding/error.h>
#include <sgcl/core/mapper.h>
#include <sgcl/encoding/graph.h>
#include <sgcl/encoding/ini.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/toml.h>
#include <sgcl/encoding/yaml.h>
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/watch.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/io/file.h>
#include <sgcl/io/os.h>
#include <sgcl/io/path.h>
#include <sgcl/io/watch.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The operations of the types and their tables are core's (core/detail/value_ops.h)
namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;
}

// The settings of a program, typed: one type with describe(field_list&),
// filled by layers, each over the one before it —
//
//     the defaults of the type
//     < a file, JSON (comments and trailing commas taken), YAML, TOML or INI
//       by its extension
//     < a .env file
//     < the environment's variables of a prefix (APP_SERVER__PORT is
//       server.port: "__" between the names, the names in any case)
//     < the command line's --server.port=8080 or --server.port 8080
//       (--flag alone true)
//
// — then checked (required fields, the constraints of validate()), and
// published as an immutable snapshot through an async::watch: a reader takes
// the current one in one load, without a lock, and a request at work goes on
// with the one it took while a newer one is published. The file is watched
// (io::watch of its directory, the editors' rename seen) and read again on
// every change; a new version is published only when it reads and checks,
// and a failure is kept, given to on_error, and the old version goes on.
//
// Placement: in encoding, which has the formats and the description, and sees
// io (the files, the environment, io::watch) and async (the watch, the task
// of the reloads) under it; none of those modules sees encoding's formats.
namespace sgcl::inline v1::encoding {
    template<class T>
    class settings {
    public:
        using error = encoding::error;
        using snapshot = tracked_ptr<const T>;

        // The layers and the reloading
        struct options {
            string file;                          // the file of the settings; "" none
            string dotenv;                        // a .env file; "" none
            string env_prefix;                    // "APP_": the variables of the prefix; "" none
            vector<string> arguments;             // the command line's arguments of the settings
            bool watch = true;                    // read the file again when it changes
            function<void(const error&)> on_error;   // a reload that failed, the old version kept
        };

        // The settings of the layers, checked: the error of the first that
        // does not read (with the layer's name: the file's path, "env APP_X",
        // "--port"), or of the check
        static expected<settings, error> load(const options& o);

        // The same read through a mapper of T: the layers' names are its
        // writable entries, set through their setters; the mapper kept for
        // the reloads
        static expected<settings, error> load(const options& o, const mapper<T>& m);

        // The current snapshot
        snapshot get() const noexcept;

        // A receiver of the versions: co_await r.changed() for the next
        typename async::watch<T>::receiver subscribe() const noexcept;

        // The failure of the last reload, nullopt after one that succeeded
        optional<error> last_error() const noexcept;

        // No more reloads: the file no longer watched, the versions closed
        // (a receiver sees closed(), get() the last snapshot). The watch
        // of the file is let go of at the call: its task ends on its own
        // and closes the watch's descriptors, without a wait. Every copy is
        // the same settings, closed too; a second close does nothing.
        // Without it the watch ends once no copy is held, at the collection
        // (RULES 3.13)
        void close() const noexcept;

    private:
        struct State {
            options o;
            mapper<T> m;
            async::watch<T> current;
            atomic<tracked_ptr<error>> failed;
            async::stop_source stop;

            explicit State(const options& opts, const mapper<T>& mm, T first)
            : o(opts), m(mm), current(std::move(first)) {
            }

            // The watch ends with the last copy of the settings: the reload
            // task holds the state by a weak_ptr, so the state dies once the
            // program lets go of it, and its stop ends the watch (its
            // descriptors closed). Run by the sweep: the stop source is used
            // in place, never copied; its state is held by the watch's own
            // task (its token), which the reactor holds, so it is not dying
            // with this one; were it, the stop would do nothing (README of
            // core, rule 5). Then the versions end: `current` is closed, so
            // a receiver the program kept sees closed() and a waiting
            // changed() ends with false. A receiver does not keep the
            // settings. The close, run by the sweep, does nothing on a watch
            // that dies in the same sweep (no receiver left; README of core,
            // rule 5); on a live one it wakes the waiters. The wakes throw
            // nothing in a QuietWakes scope: a task woken where the workers
            // cannot start runs at the next start
            ~State() {
                async::detail::QuietWakes quiet;
                stop.request_stop();
                current.close();
            }
        };

        static expected<settings, error> _load(const options& o, const mapper<T>& m);

        explicit settings(tracked_ptr<State> s) noexcept
        : _s(std::move(s)) {
        }

        static async::task<> _reloads(weak_ptr<State> w, async::channel<io::watch_event> events, string name) noexcept;

        static async::task<bool> _reload(weak_ptr<State> w) noexcept;

        tracked_ptr<State> _s;
    };

    namespace detail {
        SGCL_API error settings_error(errc code, const std::string& where, const std::string& words);

        SGCL_API bool settings_iequal(std::string_view a, std::string_view b) noexcept;

        // The JSON of a text for the field a path names: a number, a
        // boolean or a list by the field's type, a string as it is. The
        // path's names are matched in any case and given back as the fields
        // name them; false when no field has the path
        class SettingsPaths {
        public:
            SGCL_API SettingsPaths(void* scratch, const ValueOps* ops, CallView view = {}) noexcept;

            // Why the last convert failed: unknown_field for a name no field
            // has, type_mismatch for a text the field does not take
            errc failure = errc::unknown_field;

            SGCL_API bool convert(const std::vector<std::string>& path, std::string_view text, std::vector<std::string>& names, json& out, std::string& why);

        private:
            SGCL_API bool _value(const ValueOps* ops, const MapperTable* list, const MapperEntry* f, std::string_view text, json& out, std::string& why);

            void* _p;
            const ValueOps* _ops;
            ViewSet _views;   // the call's, and the entries' a path goes through
        };

        // The value at the path set in an object, the objects on the way made:
        // the objects of the path read going down, then each set to its
        // child going up, by loops. A path is as long as the names of a
        // variable, a flag or a file's section make it, through a type that
        // holds itself by an optional or a pointer (DESIGN 545)
        SGCL_API json settings_put(const json& obj, const std::vector<std::string>& names, const json& value);

        SGCL_API std::string path_text(const std::vector<std::string>& path);

        // A file's settings as JSON by its extension; an INI file's values
        // are texts, converted by the paths as the environment's are
        template<class T>
        expected<json, error> settings_file(const string& path, SettingsPaths& paths) {
            auto bytes = io::read_file(path);
            if (!bytes) {
                return unexpected<error>(settings_error(errc::io, std::string(path.as_string_view()), std::string(bytes.error().message().as_string_view())));
            }
            const string text(*bytes);
            std::string ext(io::path::ext(path).as_string_view());
            for (char& c : ext) {
                c = c >= 'A' && c <= 'Z' ? char(c + 32) : c;
            }
            auto failed = [&](const error& e) {
                return unexpected<error>(settings_error(e.code(), std::string(path.as_string_view()), std::string(e.message().as_string_view())));
            };
            if (ext == ".json" || ext == ".jsonc") {
                json::options o;
                o.comments = true;
                o.trailing_commas = true;
                auto j = json::parse(text, o);
                return j ? expected<json, error>(*j) : failed(j.error());
            }
            if (ext == ".json5") {
                json::options o;
                o.json5 = true;
                auto j = json::parse(text, o);
                return j ? expected<json, error>(*j) : failed(j.error());
            }
            if (ext == ".yaml" || ext == ".yml") {
                auto y = yaml::parse(text);
                if (!y) {
                    return failed(y.error());
                }
                // two keys of one mapping that are one setting (1 and "1",
                // true and "true"): refused, not the last silently kept
                bool collided = false;
                json j = YamlAccess::to_json(*y, &collided);
                if (collided) {
                    return unexpected<error>(settings_error(errc::duplicate_key, std::string(path.as_string_view()), "two keys of a mapping that read as one (1 and \"1\", true and \"true\")"));
                }
                return j;
            }
            if (ext == ".toml") {
                auto t = toml::parse(text);
                return t ? expected<json, error>(t->to_json()) : failed(t.error());
            }
            if (ext == ".ini" || ext == ".cfg" || ext == ".conf") {
                auto i = ini::parse(text);
                if (!i) {
                    return failed(i.error());
                }
                json out = json::object({});
                for (const auto& section : i->sections()) {
                    for (const auto& m : section.members) {
                        std::vector<std::string> keys;
                        if (!section.name.empty()) {
                            // a section [server.tls] is a path of its own
                            std::string_view n = section.name.as_string_view();
                            size_t at = 0;
                            while (true) {
                                size_t dot = n.find('.', at);
                                keys.push_back(std::string(n.substr(at, dot == std::string_view::npos ? std::string_view::npos : dot - at)));
                                if (dot == std::string_view::npos) {
                                    break;
                                }
                                at = dot + 1;
                            }
                        }
                        keys.push_back(std::string(m.key.as_string_view()));
                        std::vector<std::string> names;
                        json v;
                        std::string why;
                        if (!paths.convert(keys, m.value.as_string_view(), names, v, why)) {
                            return unexpected<error>(settings_error(paths.failure, std::string(path.as_string_view()) + " " + path_text(keys), why));
                        }
                        out = settings_put(out, names, v);
                    }
                }
                return out;
            }
            return unexpected<error>(settings_error(errc::unsupported_encoding, std::string(path.as_string_view()), "an extension of no format of settings (.json, .jsonc, .json5, .yaml, .yml, .toml, .ini)"));
        }

        // Every layer over the defaults, read into a T and checked
        template<class T>
        expected<T, error> settings_build(const typename settings<T>::options& o, const mapper<T>& m) {
            T scratch{};
            SettingsPaths paths(std::addressof(scratch), value_ops<T>(), MapperAccess::call(m));
            json merged = json::object({});
            // the file
            if (!o.file.empty()) {
                auto f = settings_file<T>(o.file, paths);
                if (!f) {
                    return unexpected<error>(std::move(f.error()));
                }
                merged = merged.merge_patch(*f);
            }
            // names of variables, as paths: after the prefix, "__" between;
            // skip_unknown: a name no setting has is passed over (the
            // environment's, which holds the variables of other programs
            // too), not refused (a .env file's, which is the program's own)
            auto variable = [&](std::string_view key, std::string_view value, const std::string& where, bool skip_unknown) -> optional<error> {
                std::vector<std::string> path;
                size_t at = 0;
                while (true) {
                    size_t sep = key.find("__", at);
                    path.push_back(std::string(key.substr(at, sep == std::string_view::npos ? std::string_view::npos : sep - at)));
                    if (sep == std::string_view::npos) {
                        break;
                    }
                    at = sep + 2;
                }
                std::vector<std::string> names;
                json v;
                std::string why;
                if (!paths.convert(path, value, names, v, why)) {
                    if (skip_unknown && paths.failure == errc::unknown_field) {
                        return nullopt;
                    }
                    return settings_error(paths.failure, where, why);
                }
                merged = settings_put(merged, names, v);
                return nullopt;
            };
            const std::string_view prefix = o.env_prefix.as_string_view();
            // the .env file: its keys of the prefix, as the environment's
            if (!o.dotenv.empty()) {
                auto bytes = io::read_file(o.dotenv);
                if (!bytes) {
                    return unexpected<error>(settings_error(errc::io, std::string(o.dotenv.as_string_view()), std::string(bytes.error().message().as_string_view())));
                }
                dotenv::options d;
                d.use_environment = false;
                auto env = dotenv::parse(string(*bytes), d);
                if (!env) {
                    return unexpected<error>(settings_error(env.error().code(), std::string(o.dotenv.as_string_view()), std::string(env.error().message().as_string_view())));
                }
                for (const auto& m : env->members()) {
                    std::string_view k = m.key.as_string_view();
                    if (!k.starts_with(prefix)) {
                        continue;
                    }
                    if (auto e = variable(k.substr(prefix.size()), m.value.as_string_view(), std::string(o.dotenv.as_string_view()) + " " + std::string(k), false)) {
                        return unexpected<error>(std::move(*e));
                    }
                }
            }
            // the environment: its variables of the prefix (with a prefix
            // only: without one, every variable of the system would be a
            // setting it has no field of). One that names no setting
            // (APP_ENGINE_VERSION of another program, APP_ alone) is passed
            // over; the ones that do are applied in the order of their
            // names, so that two of one setting in another case (APP_PORT,
            // APP_port) give the same value on every run, not the one the
            // environment happens to list last
            if (!prefix.empty()) {
                auto vars = io::environ();
                std::vector<size_t> order;   // indexes: no handle in it
                for (size_t i = 0; i < vars.size(); ++i) {
                    if (vars[i].first.as_string_view().starts_with(prefix)) {
                        order.push_back(i);
                    }
                }
                // stable: a name the environment holds twice (execve allows it)
                // applied in its order, the last winning
                std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return vars[a].first.as_string_view() < vars[b].first.as_string_view(); });
                for (size_t i : order) {
                    std::string_view key = vars[i].first.as_string_view();
                    if (auto e = variable(key.substr(prefix.size()), vars[i].second.as_string_view(), "env " + std::string(key), true)) {
                        return unexpected<error>(std::move(*e));
                    }
                }
            }
            // the command line: --a.b=v, --a.b v, --flag
            for (size_t i = 0; i < o.arguments.size(); ++i) {
                std::string_view a = o.arguments[i].as_string_view();
                if (!a.starts_with("--") || a.size() == 2) {
                    return unexpected<error>(settings_error(errc::syntax, std::string(a), "expected --name=value"));
                }
                a.remove_prefix(2);
                std::string_view name = a, value;
                bool given = false;
                if (size_t eq = a.find('='); eq != std::string_view::npos) {
                    name = a.substr(0, eq);
                    value = a.substr(eq + 1);
                    given = true;
                }
                std::vector<std::string> path;
                size_t at = 0;
                while (true) {
                    size_t dot = name.find('.', at);
                    std::string part(name.substr(at, dot == std::string_view::npos ? std::string_view::npos : dot - at));
                    for (char& c : part) {
                        c = c == '-' ? '_' : c;
                    }
                    path.push_back(part);
                    if (dot == std::string_view::npos) {
                        break;
                    }
                    at = dot + 1;
                }
                if (!given) {
                    // a value after it, unless it is a flag of its own or a boolean's
                    std::vector<std::string> names;
                    json probe;
                    std::string why;
                    const bool boolean = paths.convert(path, "true", names, probe, why) && probe.type() == json::kind::boolean;
                    if (boolean && (i + 1 >= o.arguments.size() || o.arguments[i + 1].as_string_view().starts_with("--"))) {
                        value = "true";
                    } else if (i + 1 < o.arguments.size()) {
                        value = o.arguments[++i].as_string_view();
                    } else {
                        return unexpected<error>(settings_error(errc::syntax, "--" + std::string(name), "a setting without its value"));
                    }
                }
                std::vector<std::string> names;
                json v;
                std::string why;
                if (!paths.convert(path, value, names, v, why)) {
                    return unexpected<error>(settings_error(paths.failure, "--" + std::string(name), why));
                }
                merged = settings_put(merged, names, v);
            }
            // read and checked
            auto value = merged.as(m);
            if (!value) {
                return unexpected<error>(std::move(value.error()));
            }
            auto problems = validate(*value, static_cast<const mapper_view<T>&>(m));
            if (!problems.empty()) {
                return unexpected<error>(std::move(problems[0]));
            }
            return std::move(*value);
        }
    }

    template<class T>
    SGCL_INLINE_HOT expected<settings<T>, typename settings<T>::error> settings<T>::load(const options& o) {
        return _load(o, mapper<T>());
    }

    template<class T>
    SGCL_INLINE_HOT expected<settings<T>, typename settings<T>::error> settings<T>::load(const options& o, const mapper<T>& m) {
        return _load(o, m);
    }

    template<class T>
    expected<settings<T>, typename settings<T>::error> settings<T>::_load(const options& o, const mapper<T>& m) {
        auto first = detail::settings_build<T>(o, m);
        if (!first) {
            return unexpected<error>(std::move(first.error()));
        }
        tracked_ptr<State> s = make_tracked<State>(o, m, std::move(*first));
        if (o.watch && !o.file.empty()) {
            // the directory: an editor writes a new file and renames it over
            auto events = io::watch(io::path::dir(s->o.file), io::watch_options{}, s->stop.token());
            if (!events) {
                s->failed.store(tracked_ptr<error>(make_tracked<error>(detail::settings_error(errc::io, std::string(s->o.file.as_string_view()), std::string(events.error().message().as_string_view())))));
            } else {
                async::go(_reloads(weak_ptr<State>(s), std::move(*events), io::path::base(s->o.file)));
            }
        }
        return settings(s);
    }

    // The events of the watch, each of the file read again by _reload. The
    // frame holds the state by the weak pointer alone (RULES 3.5, rules_lint
    // F1): the locked work is a child task that ends with each event, so
    // nothing of the state stays in this frame across the wait. Ends when
    // the watch ends (close(), or the state's end, which stops it) or when
    // the state is gone at an event
    template<class T>
    async::task<> settings<T>::_reloads(weak_ptr<State> w, async::channel<io::watch_event> events, string name) noexcept {
        for (;;) {
            auto e = co_await events.receive();
            if (!e) {
                co_return;
            }
            if (!e->path.empty() && io::path::base(e->path) != name) {
                continue;
            }
            if (!co_await _reload(w)) {
                events.close();
                co_return;
            }
        }
    }

    // The layers read again on the blocking pool and the version published:
    // false when the state is gone or stopped
    template<class T>
    async::task<bool> settings<T>::_reload(weak_ptr<State> w) noexcept {
        tracked_ptr<State> s = w.lock();
        if (!s || s->stop.stop_requested()) {
            co_return false;
        }
        options o = s->o;
        mapper<T> m = s->m;
        auto next = co_await async::spawn_blocking([o, m] { return detail::settings_build<T>(o, m); });
        // Stopped while the layers were read: the version or the failure
        // dropped, last_error() unchanged. A stop racing past this look is
        // caught below: the failure word put back as it was (the reloads of
        // a state run one at a time, and nothing else writes it after load)
        if (s->current.closed()) {
            co_return false;
        }
        tracked_ptr<error> was = s->failed.load();
        if (!next) {
            s->failed.store(tracked_ptr<error>(make_tracked<error>(next.error())));
            std::atomic_thread_fence(std::memory_order_seq_cst);   // the store before the look at the close (close(): the close before its caller's look at the failure)
            if (s->current.closed()) {
                s->failed.store(was);
                co_return false;
            }
            if (s->o.on_error) {
                s->o.on_error(next.error());
            }
            co_return true;
        }
        s->failed.store(tracked_ptr<error>());
        if (!s->current.send(std::move(*next))) {   // closed meanwhile: the version dropped
            s->failed.store(was);
            co_return false;
        }
        co_return true;
    }

    template<class T>
    typename settings<T>::snapshot settings<T>::get() const noexcept {
        return _s->current.load();
    }

    template<class T>
    typename async::watch<T>::receiver settings<T>::subscribe() const noexcept {
        return _s->current.subscribe();
    }

    template<class T>
    optional<typename settings<T>::error> settings<T>::last_error() const noexcept {
        tracked_ptr<error> e = _s->failed.load();
        if (!e) {
            return nullopt;
        }
        return *e;
    }

    template<class T>
    void settings<T>::close() const noexcept {
        async::detail::QuietWakes quiet;   // noexcept: a wake that cannot start the workers throws nothing, the woken task runs at the next start
        _s->stop.request_stop();
        _s->current.close();   // the versions end: receivers see closed(), a waiting changed() ends with false; get() still reads the last value
    }
}
