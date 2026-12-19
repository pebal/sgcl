//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/os.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/io/os.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/path.h>
#include <sgcl/io/user.h>
#include <src/io/detail/user.h>   // own_user
#include <src/io/file_state.h>
#include <src/io/detail/c_text.h>

#include <atomic>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::io {
    vector<pair<string, string>> environ() noexcept {
#if defined(__APPLE__)
        char** env = *_NSGetEnviron();
#else
        char** env = ::environ;
#endif
        vector<pair<string, string>> out;
        for (; env && *env; ++env) {
            std::string_view e(*env);
            auto eq = e.find('=');
            if (eq == std::string_view::npos) {
                out.push_back({string(e), string()});
            } else {
                out.push_back({string(e.substr(0, eq)), string(e.substr(eq + 1))});
            }
        }
        return out;
    }

    string expand_env(string_view text) noexcept {
        std::string_view s(text);
        std::string out;
        auto is_name = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
        for (size_t i = 0; i < s.size();) {
            if (s[i] != '$' || i + 1 == s.size()) {
                out += s[i++];
                continue;
            }
            std::string_view name;
            size_t next;
            if (s[i + 1] == '{') {
                auto close = s.find('}', i + 2);
                if (close == std::string_view::npos) {
                    out += s[i++];
                    continue;
                }
                name = s.substr(i + 2, close - i - 2);
                next = close + 1;
            } else {
                size_t j = i + 1;
                while (j < s.size() && is_name(s[j])) {
                    ++j;
                }
                if (j == i + 1) {
                    out += s[i++];
                    continue;
                }
                name = s.substr(i + 1, j - i - 1);
                next = j;
            }
            // a bare name holds letters, digits and '_' alone; a braced one
            // is the text up to its '}' and may be empty or hold '=' or a
            // NUL: getenv answers such a name nullopt, so it expands to
            // nothing and never reaches the system (DESIGN 1512)
            if (auto v = getenv(name)) {
                out.append(v->data(), v->size());
            }
            i = next;
        }
        return string(out);
    }

    namespace detail {
        expected<string, error> home_joined(std::string_view sub, const char* op, bool sub_clean) noexcept {
#if SGCL_SIMULATION
            // in a run, on its thread: the machine's home, through home_dir
            // (the process's HOME read below would answer the account that
            // started the test; DESIGN 1585)
            if (sim::detail::running() && sim::detail::on_world_thread()) [[unlikely]] {
                auto h = home_dir();
                if (!h) {
                    return fail(error(h.error().code(), op));
                }
                return io::path::join(*h, string(sub));
            }
#endif
            if (const char* env = ::getenv("HOME"); env && *env) {
                const std::string_view h(env);
                char joined[2 * 1024 + 2];
                if (h.size() + 1 + sub.size() <= sizeof joined) {
                    size_t n = h.size();
                    sgcl::detail::copy_bytes(joined, h.data(), n);
                    if (!sub.empty()) {
                        joined[n++] = '/';
                        sgcl::detail::copy_bytes(joined + n, sub.data(), sub.size());
                        n += sub.size();
                    }
                    const std::string_view j(joined, n);
                    // clean as a whole when both pieces are and the home is no "/" (which would
                    // give "//"): the pieces looked at, not the joined path again
                    const bool clean = h != "/" && h != "." && io::path::detail::is_clean(h) &&
                                       (sub.empty() || sub_clean || clean_below(sub));
                    return clean ? string(j) : io::path::clean(string(j));
                }
            }
            auto h = home_dir();
            if (!h) {
                return fail(error(h.error().code(), op));
            }
            return io::path::join(*h, string(sub));
        }
    }

    expected<string, error> cache_dir() noexcept {
#if defined(__APPLE__)
        auto h = home_dir();
        if (!h) {
            return h;
        }
        return io::path::join(*h, "Library/Caches");
#else
        return detail::xdg_home("XDG_CACHE_HOME", ".cache", "cache_dir");
#endif
    }

    expected<string, error> config_dir() noexcept {
#if defined(__APPLE__)
        auto h = home_dir();
        if (!h) {
            return h;
        }
        return io::path::join(*h, "Library/Application Support");
#else
        return detail::xdg_home("XDG_CONFIG_HOME", ".config", "config_dir");
#endif
    }

    namespace detail {
#if (defined(__APPLE__))
        const SysdirAnswer& sysdir_answer(unsigned kind) noexcept {
            static SysdirAnswer answers[sysdir::Pictures + 1];
            SysdirAnswer& a = answers[kind];
            std::call_once(a.once, [&a, kind] {
                const unsigned state = sysdir::sgcl_sysdir_start_search_path_enumeration(kind, sysdir::UserDomain);
                if (sysdir::sgcl_sysdir_get_next_search_path_enumeration(state, a.path) == 0) {
                    a.path[0] = 0;
                }
                const std::string_view p(a.path);
                a.clean_tail = p.size() > 2 && p.substr(0, 2) == "~/" && clean_below(p.substr(2));
            });
            return a;
        }

        expected<string, error> system_directory(unsigned kind, const char* op) noexcept {
            const SysdirAnswer& answer = sysdir_answer(kind);
            const char* path = answer.path;
            if (!path[0]) {
                return fail(error(std::make_error_code(std::errc::no_such_file_or_directory), op));
            }
            std::string_view p(path);
            if (p.size() >= 1 && p[0] == '~' && (p.size() == 1 || p[1] == '/')) {
                return home_joined(p.substr(p.size() == 1 ? 1 : 2), op, answer.clean_tail);
            }
            return string(p);
        }
#endif

        expected<string, error> xdg_home(const char* variable, const char* fallback, const char* op) noexcept {
            if (auto x = io::getenv(variable); x && !x->empty() && (*x)[0] == '/') {
                return *x;
            }
            auto h = home_dir();
            if (!h) {
                return fail(error(h.error().code(), op));
            }
            return io::path::join(*h, fallback);
        }

        optional<string> xdg_user_dir(std::string_view text, std::string_view key, std::string_view home) noexcept {
            optional<string> found;
            size_t pos = 0;
            while (pos < text.size()) {
                size_t end = text.find('\n', pos);
                if (end == std::string_view::npos) {
                    end = text.size();
                }
                std::string_view line = text.substr(pos, end - pos);
                pos = end + 1;
                size_t i = 0;
                while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
                    ++i;
                }
                if (line.substr(i, key.size()) != key) {
                    continue;
                }
                i += key.size();
                while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
                    ++i;
                }
                if (i >= line.size() || line[i] != '=') {
                    continue;
                }
                ++i;
                while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
                    ++i;
                }
                if (i >= line.size() || line[i] != '"') {
                    continue;
                }
                ++i;
                std::string value;
                bool closed = false;
                for (; i < line.size(); ++i) {
                    char c = line[i];
                    if (c == '\\' && i + 1 < line.size()) {
                        value += line[++i];
                    } else if (c == '"') {
                        closed = true;
                        break;
                    } else {
                        value += c;
                    }
                }
                if (!closed) {
                    continue;
                }
                if (value.compare(0, 5, "$HOME") == 0 && (value.size() == 5 || value[5] == '/')) {
                    std::string rest = value.substr(5);
                    while (!rest.empty() && rest.front() == '/') {
                        rest.erase(0, 1);
                    }
                    std::string p(home);
                    if (!rest.empty()) {
                        if (p.empty() || p.back() != '/') {
                            p += '/';
                        }
                        p += rest;
                    }
                    found = string(p);
                } else if (!value.empty() && value[0] == '/') {
                    found = string(value);
                }
                // a later line of the key takes the place of an earlier one, as the shell's assignments do
            }
            return found;
        }

        expected<string, error> xdg_user_directory(const char* key, const char* fallback, const char* op) noexcept {
            auto h = home_dir();
            if (!h) {
                return fail(error(h.error().code(), op));
            }
            auto cfg = xdg_home("XDG_CONFIG_HOME", ".config", op);
            if (cfg) {
                // read_file's std::system_error (its page: a path whose reads
                // wait, a device, a FIFO but on macOS, where the reactor's
                // thread cannot be made) is a file not read: the fallback, as
                // for a file that cannot be opened (DESIGN 1151; it ended
                // the program from this noexcept function)
                expected<vector<byte>, error> text;
                try {
                    text = _block_read_file(io::path::join(*cfg, "user-dirs.dirs"));
                } catch (const std::system_error&) {
                    return io::path::join(*h, fallback);
                }
                if (text) {
                    if (auto d = xdg_user_dir(chars_of(as_bytes(text->as_slice())), key, h->as_string_view())) {
                        return *d;
                    }
                }
            }
            return io::path::join(*h, fallback);
        }
    }

    expected<string, error> runtime_dir() noexcept {
#if SGCL_SIMULATION && defined(__APPLE__)
        // in a run, on its thread: the machine's XDG_RUNTIME_DIR, as on
        // Linux, never the per-user directory of the account that started
        // the test (DESIGN 1585)
        if (sim::detail::running() && sim::detail::on_world_thread()) [[unlikely]] {
            if (auto x = io::getenv("XDG_RUNTIME_DIR"); x && !x->empty() && (*x)[0] == '/') {
                return *x;
            }
            return detail::fail(error(std::make_error_code(std::errc::no_such_file_or_directory), "runtime_dir", "XDG_RUNTIME_DIR"));
        }
#endif
#if defined(__APPLE__)
        char path[1024 + 1];
        const size_t n = ::confstr(_CS_DARWIN_USER_TEMP_DIR, path, sizeof path);
        if (n == 0 || n > sizeof path) {
            return detail::fail(last_error("runtime_dir"));
        }
        return io::path::clean(string(path));
#else
        if (auto x = io::getenv("XDG_RUNTIME_DIR"); x && !x->empty() && (*x)[0] == '/') {
            return *x;
        }
        return detail::fail(error(std::make_error_code(std::errc::no_such_file_or_directory), "runtime_dir", "XDG_RUNTIME_DIR"));
#endif
    }

    auto standard_stream::read(span<byte> buffer) -> expected<size_t, error> {
        return _get().read(buffer);
    }

    auto standard_stream::async_read(const slice<byte>& buffer) noexcept -> async::task<expected<size_t, error>> {
        return _get().async_read(buffer);
    }

    auto standard_stream::write(span<const byte> data) -> expected<size_t, error> {
        return _get().write(data);
    }

    auto standard_stream::async_write(const slice<const byte>& data) noexcept -> async::task<expected<size_t, error>> {
        return _get().async_write(data);
    }

    auto standard_stream::file() const noexcept -> io::file {
        return detail::FileAccess::make(_held().ptr());
    }

    int standard_stream::dup_for_child() const noexcept {
        return _get().dup_for_child();
    }

    auto standard_stream::_get() const noexcept -> detail::FileState& {
        return *_held();
    }
}

namespace sgcl::inline v1::io {
    // the standard streams, constant-initialized: one of each per process
    constinit standard_stream stdin(0, "stdin");
    constinit standard_stream stdout(1, "stdout");
    constinit standard_stream stderr(2, "stderr");
}

namespace sgcl::inline v1::io {
    vector<string> args() noexcept {
        vector<string> out;
#if defined(__APPLE__)
        int argc = *_NSGetArgc();
        char** argv = *_NSGetArgv();
        for (int i = 0; i < argc; ++i) {
            out.push_back(string(argv[i]));
        }
#else
        if (auto r = detail::_block_read_file("/proc/self/cmdline")) {
            auto text = detail::chars_of(as_bytes(r->as_slice()));
            size_t pos = 0;
            while (pos < text.size()) {
                size_t end = text.find('\0', pos);
                if (end == std::string_view::npos) {
                    end = text.size();
                }
                out.push_back(string(text.substr(pos, end - pos)));
                pos = end + 1;
            }
        }
#endif
        return out;
    }

    namespace detail {
        bool clean_below(std::string_view p) noexcept {
            return io::path::detail::is_clean(p) && p.front() != '/' && p != "." &&
                   !(p.substr(0, 2) == ".." && (p.size() == 2 || p[2] == '/'));
        }
    }

    expected<string, error> data_dir() noexcept {
#if defined(__APPLE__)
        return detail::system_directory(detail::sysdir::ApplicationSupport, "data_dir");
#else
        return detail::xdg_home("XDG_DATA_HOME", ".local/share", "data_dir");
#endif
    }

    expected<string, error> state_dir() noexcept {
#if defined(__APPLE__)
        return detail::system_directory(detail::sysdir::ApplicationSupport, "state_dir");
#else
        return detail::xdg_home("XDG_STATE_HOME", ".local/state", "state_dir");
#endif
    }

    expected<string, error> documents_dir() noexcept {
#if defined(__APPLE__)
        return detail::system_directory(detail::sysdir::Documents, "documents_dir");
#else
        return detail::xdg_user_directory("XDG_DOCUMENTS_DIR", "Documents", "documents_dir");
#endif
    }

    expected<string, error> downloads_dir() noexcept {
#if defined(__APPLE__)
        return detail::system_directory(detail::sysdir::Downloads, "downloads_dir");
#else
        return detail::xdg_user_directory("XDG_DOWNLOAD_DIR", "Downloads", "downloads_dir");
#endif
    }

    expected<string, error> desktop_dir() noexcept {
#if defined(__APPLE__)
        return detail::system_directory(detail::sysdir::Desktop, "desktop_dir");
#else
        return detail::xdg_user_directory("XDG_DESKTOP_DIR", "Desktop", "desktop_dir");
#endif
    }

    expected<string, error> pictures_dir() noexcept {
#if defined(__APPLE__)
        return detail::system_directory(detail::sysdir::Pictures, "pictures_dir");
#else
        return detail::xdg_user_directory("XDG_PICTURES_DIR", "Pictures", "pictures_dir");
#endif
    }

    expected<string, error> executable() noexcept {
        char buf[4096];
#if defined(__APPLE__)
        uint32_t size = sizeof buf;
        if (_NSGetExecutablePath(buf, &size) != 0) {
            return detail::fail(error(std::make_error_code(std::errc::filename_too_long), "executable"));
        }
        char real[PATH_MAX];
        if (!::realpath(buf, real)) {
            return detail::fail(last_error("executable", string(buf)));
        }
        return string(real);
#else
        // readlink(2) cuts a target longer than the buffer without a word:
        // a result that fills it may be cut, ENAMETOOLONG then; a deleted
        // binary's link ends in " (deleted)" (proc(5)), taken off as Go's
        // os.Executable does (audit io-rest 12)
        ssize_t n = ::readlink("/proc/self/exe", buf, sizeof buf);
        if (n < 0) {
            return detail::fail(last_error("executable", "/proc/self/exe"));
        }
        if (static_cast<size_t>(n) >= sizeof buf) {
            return detail::fail(error(std::make_error_code(std::errc::filename_too_long), "executable", "/proc/self/exe"));
        }
        std::string_view path(buf, static_cast<size_t>(n));
        static constexpr std::string_view Deleted = " (deleted)";
        if (path.size() > Deleted.size() && path.substr(path.size() - Deleted.size()) == Deleted) {
            path.remove_suffix(Deleted.size());
        }
        return string(path);
#endif
    }

    auto standard_stream::_held() const noexcept -> root_ptr<detail::FileState>& {
        root_ptr<detail::FileState>* p = _file.load(std::memory_order_acquire);
        if (!p) {
            auto made = new root_ptr<detail::FileState>(detail::std_stream(_fd, _name));
            if (_file.compare_exchange_strong(p, made, std::memory_order_acq_rel, std::memory_order_acquire)) {
                p = made;
            } else {
                delete made;
            }
        }
        return *p;
    }

    [[noreturn]] void exit(int code) noexcept {
        std::fflush(nullptr);
        ::_exit(code);
    }
}

namespace sgcl::inline v1::io {
    optional<string> getenv(string_view name) noexcept {
        if (!detail::env_name_valid(name)) [[unlikely]] {   // empty, '=' or a NUL: no variable has such a name (DESIGN 1512)
            return nullopt;
        }
#if SGCL_SIMULATION
        if (sim::detail::running() && sim::detail::on_world_thread()) [[unlikely]] {   // the machine's environment (sim::machine_options); a thread outside the run reads the process's own (DESIGN 909)
            auto v = sim::detail::machine_getenv(name);
            return v ? optional<string>(string(*v)) : nullopt;
        }
#endif
        const char* v = ::getenv(detail::CText(name).c_str());
        if (!v) {
            return nullopt;
        }
        return optional<string>(std::in_place, v);   // the string made in the optional, no move (DESIGN 1512)
    }

    namespace detail {
        bool env_in_place(string_view name, string_view& value) noexcept {
            value = string_view();
            if (!env_name_valid(name)) [[unlikely]] {   // names no variable, getenv's answer (DESIGN 1512)
                return true;
            }
#if SGCL_SIMULATION
            if (sim::detail::running() && sim::detail::on_world_thread()) [[unlikely]] {   // the machine's environment: read through getenv (DESIGN 909)
                return false;
            }
#endif
            if (const char* v = ::getenv(CText(name).c_str())) {
                value = string_view(v);
            }
            return true;
        }
    }

    string env(string_view name, const string& fallback) noexcept {
        if (!detail::env_name_valid(name)) [[unlikely]] {   // names no variable (DESIGN 1512)
            return fallback;
        }
#if SGCL_SIMULATION
        if (sim::detail::running() && sim::detail::on_world_thread()) [[unlikely]] {
            auto v = sim::detail::machine_getenv(name);
            return v && !v->empty() ? string(*v) : fallback;
        }
#endif
        const char* v = ::getenv(detail::CText(name).c_str());
        if (!v || !*v) {
            return fallback;
        }
        return string(v);
    }

    expected<void, error> setenv(string_view name, string_view value) noexcept {
        // refused before the system and before a simulated machine's map,
        // so that a run and the process answer alike: the system would set
        // the name cut at a NUL, or a value cut at one, and answer success
        // (DESIGN 1512); an empty name or one with '=' is EINVAL there too
        if (!detail::env_name_valid(name) || detail::nul_inside(value)) [[unlikely]] {
            return detail::env_refused("setenv", name);
        }
#if SGCL_SIMULATION
        if (sim::detail::running() && sim::detail::on_world_thread()) [[unlikely]] {
            (void)sim::detail::machine_setenv(name, value, false);
            return {};
        }
#endif
        if (::setenv(detail::CText(name).c_str(), detail::CText(value).c_str(), 1) != 0) {
            return detail::fail(last_error("setenv", string(name)));
        }
        return {};
    }

    expected<void, error> unsetenv(string_view name) noexcept {
        if (!detail::env_name_valid(name)) [[unlikely]] {   // as setenv's (DESIGN 1512): the system would remove the name cut at a NUL
            return detail::env_refused("unsetenv", name);
        }
#if SGCL_SIMULATION
        if (sim::detail::running() && sim::detail::on_world_thread()) [[unlikely]] {
            (void)sim::detail::machine_setenv(name, std::string_view(), true);
            return {};
        }
#endif
        if (::unsetenv(detail::CText(name).c_str()) != 0) {
            return detail::fail(last_error("unsetenv", string(name)));
        }
        return {};
    }

    expected<string, error> working_dir() noexcept {
#if SGCL_SIMULATION
        if (sim::detail::running()) [[unlikely]] {
            return string("/");   // a machine's working directory
        }
#endif
        char buf[4096];
        if (!::getcwd(buf, sizeof buf)) {
            return detail::fail(last_error("getcwd"));
        }
        return string(buf);
    }

    expected<void, error> chdir(string_view path) noexcept {
        if (io::detail::nul_inside(path)) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return io::detail::nul_refused("chdir", path);
        }
#if SGCL_SIMULATION
        if (sim::detail::running()) [[unlikely]] {
            sim::detail::escape("io::chdir: the process's working directory in a simulation run");
        }
#endif
        if (::chdir(detail::CText(path).c_str()) != 0) {
            return detail::fail(last_error("chdir", string(path)));
        }
        return {};
    }

    expected<string, error> home_dir() noexcept {
        if (auto h = getenv("HOME"); h && !h->empty()) {
            return *h;
        }
#if SGCL_SIMULATION
        // in a run, on its thread: the machine's HOME (getenv reads the
        // machine's environment above), else the home of the account its
        // tasks run as, never the process's (DESIGN 1579, 1585)
        if (sim::detail::running() && sim::detail::on_world_thread()) [[unlikely]] {
            if (auto u = current_user(); u && !u->home.empty()) {
                return u->home;
            }
            return detail::fail(error(std::make_error_code(std::errc::no_such_file_or_directory), "home_dir"));
        }
#endif
#if !defined(_WIN32)
        if (const auto& own = detail::own_user(); own && !own->u.home.empty()) {
            return own->u.home;
        }
#endif
        return detail::fail(error(std::make_error_code(std::errc::no_such_file_or_directory), "home_dir"));
    }

    expected<string, error> hostname() noexcept {
#if SGCL_SIMULATION
        if (sim::detail::running() && sim::detail::on_world_thread()) [[unlikely]] {
            return string(sim::detail::machine_hostname());
        }
#endif
        char buf[256];
        if (::gethostname(buf, sizeof buf) != 0) {
            return detail::fail(last_error("hostname"));
        }
        buf[sizeof buf - 1] = 0;
        return string(buf);
    }
}
