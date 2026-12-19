//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/exec.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/io/exec.h>
#include <src/async/wake_walk.h>
#include <sgcl/io/detail/bind.h>   // used_empty
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timeout.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/core/detail/resource_limit.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/fork_lock.h>
#include <sgcl/io/detail/posix_tty.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/path.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/stream.h>
#include <sgcl/io/writer.h>
#include <src/io/exec_state.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <mutex>
#include <signal.h>
#include <string>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::io {
    int process::pid() const {
        return _get().pid();
    }

    auto process::signal(int sig) const -> expected<void, error> {
        return _get().signal(sig);
    }

    auto process::kill() const -> expected<void, error> {
        return _get().kill();
    }

    auto process::wait() const -> expected<process_state, error> {
        return _get().wait();
    }

    auto process::async_wait() const -> async::task<expected<process_state, error>> {
        return _get().async_wait();
    }

    auto process::release() const -> expected<void, error> {
        return _get().release();
    }

    auto process::_get() const -> detail::ProcessState& {
        if (!_state) [[unlikely]] {
            detail::used_empty("io::process");
        }
        return *_state;
    }

    namespace detail {
        constinit std::atomic<void (*)(int)> spawn_child_test_hook = {nullptr};

        auto ProcessAccess::make(int pid) noexcept -> process {
            return process(make_tracked<ProcessState>(pid));
        }
    }

    auto command::stdin_pipe() noexcept -> expected<file, error> {
        if (in || process) {
            return detail::fail(error(std::make_error_code(std::errc::invalid_argument), "stdin_pipe", path));
        }
        auto p = pipe();
        if (!p) {
            return detail::fail(p);
        }
        _child_end(p->read);
        _child_ends.push_back(p->read);
        in = p->read;
        _pipes.push_back(p->write);
        return p->write;
    }

    auto command::stdout_pipe() noexcept -> expected<file, error> {
        if (out || process) {
            return detail::fail(error(std::make_error_code(std::errc::invalid_argument), "stdout_pipe", path));
        }
        auto p = pipe();
        if (!p) {
            return detail::fail(p);
        }
        _child_end(p->write);
        _child_ends.push_back(p->write);
        out = p->write;
        _pipes.push_back(p->read);
        return p->read;
    }

    auto command::stderr_pipe() noexcept -> expected<file, error> {
        if (err || process) {
            return detail::fail(error(std::make_error_code(std::errc::invalid_argument), "stderr_pipe", path));
        }
        auto p = pipe();
        if (!p) {
            return detail::fail(p);
        }
        _child_end(p->write);
        _child_ends.push_back(p->write);
        err = p->write;
        _pipes.push_back(p->read);
        return p->read;
    }
}

namespace sgcl::inline v1::io {
    auto process_state::to_string() const noexcept -> string {
        if (exited()) {
            return string("exit status ") + sgcl::to_string(exit_code());
        }
        if (signaled()) {
            std::string s = "signal: " + _signal_name(signal());
#ifdef WCOREDUMP
            if (WCOREDUMP(_status)) {
                s += " (core dumped)";
            }
#endif
            return string(s);
        }
        return "";
    }

    auto process_state::_signal_name(int sig) noexcept -> std::string {
        const char* text = ::strsignal(sig);
        std::string name = text ? text : "";
        auto colon = name.rfind(": ");   // macOS: "Killed: 9"
        if (colon != std::string::npos && colon + 2 < name.size()
            && name.find_first_not_of("0123456789", colon + 2) == std::string::npos) {
            name.erase(colon);
        }
        if (name.empty() || name.starts_with("Unknown signal") || name.starts_with("Real-time signal")) {
            return "signal " + std::to_string(sig);
        }
        if (name.size() > 1 && name[0] >= 'A' && name[0] <= 'Z' && name[1] >= 'a' && name[1] <= 'z') {
            name[0] = char(name[0] - 'A' + 'a');
        }
        return name;
    }

    process_state::process_state(int pid, int status, const rusage& usage) noexcept
    : _pid(pid)
    , _status(status)
    , _user(std::chrono::seconds(usage.ru_utime.tv_sec) + std::chrono::microseconds(usage.ru_utime.tv_usec))
    , _system(std::chrono::seconds(usage.ru_stime.tv_sec) + std::chrono::microseconds(usage.ru_stime.tv_usec)) {
    }

    expected<string, error> look_path(const string& file) noexcept {
        auto executable = [](const std::string& p) {
            struct stat st;
            return ::stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode) && ::access(p.c_str(), X_OK) == 0;
        };
        if (file.empty()) {
            return detail::fail(error(errc::not_found, "look_path", file));
        }
        if (file.contains('\0')) [[unlikely]] {   // the system would end it at the NUL: refused as every io path is (DESIGN 997)
            return detail::fail(error(errc::invalid_path, "look_path", file));
        }
        if (file.contains('/')) {
            if (executable(file.str())) {
                return file;
            }
            return detail::fail(error(errc::not_found, "look_path", file));
        }
        const char* env = ::getenv("PATH");
        const std::string paths = env ? env : "";
        size_t start = 0;
        while (start < paths.size()) {
            const size_t colon = paths.find(':', start);
            const size_t end = colon == std::string::npos ? paths.size() : colon;
            std::string dir = paths.substr(start, end - start);
            start = end + 1;
            if (dir.empty()) {
                dir = ".";
            }
            std::string candidate = dir + '/' + file.str();
            if (executable(candidate)) {
                if (dir[0] != '/') {   // the current directory's: Go's ErrDot
                    return detail::fail(error(errc::not_found, "look_path", file));
                }
                return string(candidate);
            }
        }
        return detail::fail(error(errc::not_found, "look_path", file));
    }

    command::command(const string& name, vector<string> arguments) noexcept
    : path(name)
    , args(std::move(arguments)) {
    }

    auto command::start() -> expected<void, error> {
#if SGCL_SIMULATION
        if (sim::detail::running()) [[unlikely]] {
            sim::detail::escape("io::command: a child process in a simulation run");
        }
#endif
        if (process) {
            return detail::fail(error(errc::process_done, "start", path));
        }
        if (auto valid = _valid(); !valid) {
            return valid;
        }
        const string name = path;   // argv[0] unless argv0 says otherwise: the name as given, as Go's Args[0]
        if (!path.contains('/')) {
            auto found = look_path(path);
            if (!found) {
                return detail::fail(found);
            }
            path = *found;
        } else if (auto found = look_path(!dir.empty() && !io::path::is_abs(path) ? io::path::join(dir, path) : path); !found) {
            return detail::fail(found);
        }
        Spawn spawn(*this, name);
        auto arranged = spawn.arrange();
        if (!arranged) {
            return detail::fail(arranged);
        }
        int pid = 0;
        int rc = spawn.spawn(pid);
        if (rc != 0) {
            errno = rc;
            return detail::fail(last_error("start", path));
        }
        spawn.close_child_ends();
        for (auto& f : _child_ends) {   // the child's ends of stdin_pipe and the others: the child has them, this side lets go
            (void)f.close();
        }
        _child_ends.clear();
        process = detail::ProcessAccess::make(pid);
        _done = make_tracked<async::detail::ChannelState<void>>();
        for (auto& f : spawn.parent_ends) {
            _pipes.push_back(f);
        }
        // The copying tasks and the stop's watcher started, then the first
        // error rethrown (DESIGN 1130): where the workers cannot start, a
        // task's start throws std::system_error with the task queued for
        // their next start (rule 5 of async), and the start goes on to its
        // end: every copier kept for wait(), the parent's ends the command's,
        // the watcher there. A throw at the first left the others never
        // started, their ends to the collector and no watcher
        async::detail::WakeWalk walk;
        for (auto& c : spawn.copies) {   // the copying tasks run from now, as Go's goroutines do
            _copies.push_back(std::move(c));
            walk([this] { (void)_copies.back().spawn(); });
        }
        if (stop.stop_possible()) {
            walk([this] { async::go(_watch_stop(process, stop, _done)); });
        }
        walk.rethrow();
        return {};
    }

    command::Spawn::Spawn(command& c, const string& given) noexcept
    : cmd(c)
    , name(given) {
        ::posix_spawn_file_actions_init(&actions);
        ::posix_spawnattr_init(&attr);
    }

    command::Spawn::~Spawn() {
        ::posix_spawn_file_actions_destroy(&actions);
        ::posix_spawnattr_destroy(&attr);
        if (null_fd >= 0) {
            ::close(null_fd);
        }
        for (int fd : held) {
            ::close(fd);
        }
        close_child_ends();
    }

    auto command::Spawn::arrange() noexcept -> expected<void, error> {
        argv_storage.push_back(cmd.argv0 ? cmd.argv0->str() : name.str());
        for (auto& a : cmd.args) {
            argv_storage.push_back(a.str());
        }
        for (auto& a : argv_storage) {
            argv.push_back(a.data());
        }
        argv.push_back(nullptr);
        if (cmd.env) {
            for (auto& [k, v] : *cmd.env) {
                env_storage.push_back(k.str() + '=' + v.str());
            }
            for (auto& e : env_storage) {
                envp.push_back(e.data());
            }
            envp.push_back(nullptr);
        } else {
            for (char** e = ::environ; *e; ++e) {
                envp.push_back(*e);
            }
            envp.push_back(nullptr);
        }
        short flags = 0;
        if (cmd.set_pgid) {
            flags |= POSIX_SPAWN_SETPGROUP;
            ::posix_spawnattr_setpgroup(&attr, 0);
        }
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
        flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;   // every descriptor but the three arranged is closed in the child (Apple)
#endif
        if (!cmd._terminal.empty()) {   // pty::start: a session of its own, whose controlling terminal the first open of the terminal below makes
#ifdef POSIX_SPAWN_SETSID
            flags |= POSIX_SPAWN_SETSID;
            // and every signal as a new login session has it, as
            // sshd and a terminal emulator give it: the default
            // disposition (a signal the program ignores is ignored
            // in its children too, SIGINT and SIGQUIT in whatever a
            // shell started in the background, and ^C would do
            // nothing) and none blocked
            sigset_t all;
            sigset_t none;
            sigfillset(&all);
            sigemptyset(&none);
            ::posix_spawnattr_setsigdefault(&attr, &all);
            ::posix_spawnattr_setsigmask(&attr, &none);
            flags |= POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK;
#else
            errno = ENOTSUP;
            return detail::fail(last_error("start", cmd.path));
#endif
        }
        ::posix_spawnattr_setflags(&attr, flags);
        if (!cmd.dir.empty()) {
            int rc = _addchdir(cmd.dir.c_str());
            if (rc != 0) {
                errno = rc;
                return detail::fail(last_error("start", cmd.dir));
            }
            steps.push_back(Step{Step::chdir, -1, -1});
        }
        if (auto r = _input(cmd.in, 0); !r) {
            return r;
        }
        if (cmd.out && cmd.out == cmd.err) {   // one writer for both: one pipe, or one descriptor
            if (auto r = _output(cmd.out, 1); !r) {
                return r;
            }
            ::posix_spawn_file_actions_adddup2(&actions, 1, 2);
            steps.push_back(Step{Step::dup, 1, 2});
            return {};
        }
        if (auto r = _output(cmd.out, 1); !r) {
            return r;
        }
        return _output(cmd.err, 2);
    }

    void command::Spawn::close_child_ends() noexcept {
        for (auto& f : child_ends) {
            (void)f.close();
        }
        child_ends.clear();
    }

    int command::Spawn::spawn(int& pid) noexcept {
        sgcl::detail::os::ResourceLimit files;
        const bool restore = sgcl::detail::os::open_files_to_restore(files);
        // The child that gets back the limit of open files the runtime
        // raised (resource_limit.h) is forked: its limit is set by
        // setrlimit between the fork and the exec, since posix_spawnattr
        // has no attribute for a resource limit, on macOS or in glibc, and
        // Apple's private SPI for one is undocumented (RULES §5): the
        // rule's second fork beside pty::start on macOS (DESIGN 905, 910)
#if defined(__APPLE__)
        if (!cmd._terminal.empty() || restore) {   // a pty (DESIGN 496) or the limit restored (DESIGN 905)
            return _spawn_forked(pid, restore ? &files : nullptr);
        }
        return ::posix_spawn(&pid, cmd.path.c_str(), &actions, &attr, argv.data(), envp.data());
#else
        if (restore) {   // the limit restored (DESIGN 905)
            return _spawn_forked(pid, &files);
        }
        std::unique_lock forking(detail::fork_lock());
        return ::posix_spawn(&pid, cmd.path.c_str(), &actions, &attr, argv.data(), envp.data());
#endif
    }

    int command::Spawn::_spawn_forked(int& pid, const sgcl::detail::os::ResourceLimit* files) noexcept {
        // the report pipe and the fork under the fork lock, held
        // exclusively up to the fork's return (detail/fork_lock.h):
        // no descriptor another thread made is without its flag
        // in the child, the report pipe's own write end in no
        // other child (a start() that would wait for that child's
        // end, audit io-slog 6)
        std::unique_lock forking(detail::fork_lock());
        int report[2];
        if (::pipe(report) != 0) {
            return errno;
        }
        ::fcntl(report[0], F_SETFD, FD_CLOEXEC);
        ::fcntl(report[1], F_SETFD, FD_CLOEXEC);
        sigset_t all;
        sigset_t old;
        sigfillset(&all);
        ::pthread_sigmask(SIG_SETMASK, &all, &old);
        const char* file = cmd.path.c_str();
        const bool on_terminal = !cmd._terminal.empty();
        const char* terminal = cmd._terminal.c_str();
        const bool own_group = cmd.set_pgid && !on_terminal;   // a session's leader leads its group already
        const char* dir = cmd.dir.empty() ? nullptr : cmd.dir.c_str();
        char* const* args = argv.data();
        char* const* vars = envp.data();
        const Step* step = steps.data();
        const size_t count = steps.size();
#if defined(__linux__)
        const pid_t child = ::vfork();
#else
        const pid_t child = ::fork();
#endif
        if (child == 0) {
            int out = report[1];
            ::close(report[0]);
            if (out < 3) {   // out of the way of the three the steps make
                out = ::fcntl(out, F_DUPFD_CLOEXEC, 3);
            }
            auto fail = [out]() {
                const int e = errno;
                (void)!::write(out, &e, sizeof e);
                if (auto hook = detail::spawn_child_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                    hook(1);
                }
                ::_exit(127);
            };
            struct sigaction standard = {};
            standard.sa_handler = SIG_DFL;
            for (int sig = 1; sig < NSIG; ++sig) {
                if (on_terminal) {
                    (void)::sigaction(sig, &standard, nullptr);   // SIGKILL and SIGSTOP refuse: they are their default
                } else {
                    struct sigaction now = {};
                    if (::sigaction(sig, nullptr, &now) == 0 && now.sa_handler != SIG_DFL && now.sa_handler != SIG_IGN) {
                        (void)::sigaction(sig, &standard, nullptr);
                    }
                }
            }
            if (on_terminal) {
                sigset_t none;
                sigemptyset(&none);
                (void)::sigprocmask(SIG_SETMASK, &none, nullptr);
                if (::setsid() < 0) {
                    fail();
                }
            } else {
                (void)::sigprocmask(SIG_SETMASK, &old, nullptr);
                if (own_group && ::setpgid(0, 0) < 0) {
                    fail();
                }
            }
            if (files) {
                (void)sgcl::detail::os::sgcl_setrlimit(sgcl::detail::os::LimitOpenFiles, files);   // as Go, a refusal leaves the child as it is
            }
            bool controlling = false;
            for (size_t i = 0; i < count; ++i) {
                const Step& s = step[i];
                int r = 0;
                if (s.kind == Step::dup) {
                    r = s.fd == s.target ? ::fcntl(s.target, F_SETFD, 0) : ::dup2(s.fd, s.target);
                } else if (s.kind == Step::inherit) {
                    r = ::fcntl(s.fd, F_SETFD, 0);
                } else if (s.kind == Step::chdir) {
                    r = ::chdir(dir);
                } else {
                    const int t = ::open(terminal, O_RDWR);
                    r = t;
                    if (t >= 0 && !controlling) {
                        r = detail::tty::sgcl_ioctl(t, detail::tty::SetControlling, 0);
                        controlling = r == 0;
                    }
                    if (r >= 0 && t != s.target) {
                        r = ::dup2(t, s.target);
                        ::close(t);
                    }
                }
                if (r < 0) {
                    fail();
                }
            }
            if (auto hook = detail::spawn_child_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook(0);
            }
            ::execve(file, args, vars);
            fail();
        }
        const int forked = child < 0 ? errno : 0;
        forking.unlock();
        ::pthread_sigmask(SIG_SETMASK, &old, nullptr);
        ::close(report[1]);
        if (child < 0) {
            ::close(report[0]);
            return forked;
        }
        // the child's way to its exec (the report's end closed by it), or
        // to the report of a failure and then its exit, is a wait for
        // another process. After a fork (macOS) it is parked for its time
        // (RULES 3.15a, DESIGN 598), the read and the reap alone in the
        // parked calls. After the vfork (Linux) the kernel held this thread
        // in the vfork until the child's exec or _exit, outside the park
        // (a short time: the child makes only system calls), and the read
        // and the reap below return at once, or after a moment, parked: the
        // thread goes on when the child gives back the memory they shared,
        // which comes before its exec closes the report's end (close-on-exec)
        // and before an ended child can be reaped
        int failed = 0;
        ssize_t n;
        sgcl::detail::parked([&] {
            do {
                n = ::read(report[0], &failed, sizeof failed);
            } while (n < 0 && errno == EINTR);
        });
        ::close(report[0]);
        if (n == ssize_t(sizeof failed)) {
            int status;
            sgcl::detail::parked([&] {
                while (::waitpid(child, &status, 0) < 0 && errno == EINTR) {
                }
            });
            return failed;
        }
        pid = child;
        return 0;
    }

    int command::Spawn::_null() noexcept {
        if (null_fd < 0) {
            null_fd = ::open("/dev/null", O_RDWR | O_CLOEXEC);
        }
        return null_fd;
    }

    auto command::Spawn::_input(const io::reader& r, int target) noexcept -> expected<void, error> {
        if (!r) {
            return _dup(_null(), target);
        }
        if (const int fd = _own(r); fd >= 0) {   // a file, a standard stream: a descriptor of the same open file
            return _dup(fd, target);
        } else if (fd == -2) {
            return detail::fail(last_error("start", cmd.path));
        }
        auto p = pipe();
        if (!p) {
            return detail::fail(p);
        }
        command::_child_end(p->read);
        if (auto d = _dup(p->read.fd(), target); !d) {
            return d;
        }
        child_ends.push_back(p->read);
        parent_ends.push_back(p->write);
        copies.push_back(_copy_in(r, p->write));
        return {};
    }

    auto command::Spawn::_output(const io::writer& w, int target) noexcept -> expected<void, error> {
        if (!w) {
            return _dup(_null(), target);
        }
        if (const int fd = _own(w); fd >= 0) {
            return _dup(fd, target);
        } else if (fd == -2) {
            return detail::fail(last_error("start", cmd.path));
        }
        auto p = pipe();
        if (!p) {
            return detail::fail(p);
        }
        command::_child_end(p->write);
        if (auto d = _dup(p->write.fd(), target); !d) {
            return d;
        }
        child_ends.push_back(p->write);
        parent_ends.push_back(p->read);
        copies.push_back(_copy_out(w, p->read));
        return {};
    }

    int command::Spawn::_addchdir(const char* dir) noexcept {
#if defined(__APPLE__) && defined(__MAC_OS_X_VERSION_MIN_REQUIRED) && __MAC_OS_X_VERSION_MIN_REQUIRED >= 260000
        return ::posix_spawn_file_actions_addchdir(&actions, dir);
#elif defined(__APPLE__) || defined(__GLIBC__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        return ::posix_spawn_file_actions_addchdir_np(&actions, dir);
#pragma clang diagnostic pop
#else
        (void)dir;
        return ENOTSUP;
#endif
    }

    auto command::Spawn::_dup(int fd, int target) noexcept -> expected<void, error> {
        if (fd < 0) {
            return detail::fail(last_error("start", cmd.path));
        }
        if (fd < 3 && fd != target && fd != cmd._terminal_fd) {
            const int high = ::fcntl(fd, F_DUPFD_CLOEXEC, 3);
            if (high < 0) {
                return detail::fail(last_error("start", cmd.path));
            }
            held.push_back(high);
            fd = high;
        }
        if (fd == cmd._terminal_fd) {
            steps.push_back(Step{Step::open_terminal, -1, target});
            // the terminal of a pty opened in the child by its name,
            // not inherited: a session leader without a controlling
            // terminal that opens one (no O_NOCTTY) acquires it, on
            // Linux and on macOS alike, where TIOCSCTTY after a fork
            // is not to be had (no fork: the collector's threads)
            int rc = ::posix_spawn_file_actions_addopen(&actions, target, cmd._terminal.c_str(), O_RDWR, 0);
            if (rc != 0) {
                errno = rc;
                return detail::fail(last_error("start", cmd.path));
            }
            return {};
        }
        steps.push_back(fd == target ? Step{Step::inherit, fd, target} : Step{Step::dup, fd, target});
#ifdef __APPLE__
        int rc = fd == target ? ::posix_spawn_file_actions_addinherit_np(&actions, fd) : ::posix_spawn_file_actions_adddup2(&actions, fd, target);
#else
        int rc = ::posix_spawn_file_actions_adddup2(&actions, fd, target);
#endif
        if (rc != 0) {
            errno = rc;
            return detail::fail(last_error("start", cmd.path));
        }
        return {};
    }

    auto command::Spawn::_copy_in(io::reader from, file to) noexcept -> async::task<expected<void, error>> {
        auto copied = co_await io::async_copy(to, from);
        auto closed = to.close();   // the child sees the end of its input
        if (!copied && copied.error().code() != std::errc::broken_pipe) {
            co_return detail::fail(copied);
        }
        co_return closed;
    }

    auto command::Spawn::_copy_out(io::writer to, file from) noexcept -> async::task<expected<void, error>> {
        auto copied = co_await io::async_copy(to, from);
        if (!copied) {
            co_return detail::fail(copied);
        }
        co_return expected<void, error>();
    }

    auto command::_watch_stop(io::process p, async::stop_token stop, tracked_ptr<async::detail::ChannelState<void>> done) noexcept -> async::task<void> {
        bool stopped = false;
        co_await async::select(stop.on_stop([&] { stopped = true; }), done->on_receive([] {}));
        if (stopped) {
            (void)p.kill();
        }
    }

    auto command::_await_copies() noexcept -> async::task<CopiesEnded> {
        CopiesEnded r;
        auto kept = [&r](const expected<void, error>& copied) {
            if (!copied && !r.failed) {
                r.failed = copied.error();
            }
        };
        if (wait_delay == duration::zero()) {
            for (auto& c : _copies) {
                kept(co_await c);
            }
        } else {
            auto deadline = clock::now() + wait_delay;
            for (auto& c : _copies) {
                auto left = deadline - clock::now();
                if (left <= duration::zero()) {
                    r.waited = detail::fail(error(errc::wait_delay, "wait", path));
                } else if (auto done = co_await async::with_timeout(std::move(c), left)) {
                    kept(*done);
                    continue;
                } else {
                    r.waited = detail::fail(error(errc::wait_delay, "wait", path));
                }
                for (auto& p : _pipes) {
                    (void)p.close();
                }
                break;
            }
        }
        _copies.clear();
        co_return r;
    }

    auto command::_finish(expected<process_state, error> ended, CopiesEnded copies) noexcept -> expected<void, error> {
        if (_done) {
            // The watcher of the stop (_watch_stop) woken quietly: the end of
            // the command, which nobody can answer, and its wake where the
            // workers cannot start would end the program through the
            // noexcept; the task is queued for their next start, where it
            // finds the command ended and kills nothing (DESIGN 1130)
            async::detail::QuietWakes quiet;
            _done->close();
        }
        for (auto& p : _pipes) {   // the program's ends of the pipes: an input's, so that the child... has ended already; an output's, drained by its task
            (void)p.close();
        }
        _pipes.clear();
        if (!ended) {
            return detail::fail(ended);
        }
        state = *ended;
        if (!copies.waited) {
            return copies.waited;
        }
        if (!ended->success()) {
            return detail::fail(error(errc::exit_status, "wait", path));
        }
        if (copies.failed) {
            return detail::fail(std::move(*copies.failed));
        }
        return {};
    }

    auto command::_valid() const noexcept -> expected<void, error> {
        auto bad = [this]() {
            return detail::fail(error(std::make_error_code(std::errc::invalid_argument), "start", path));
        };
        // a path handed to the system with a NUL inside: errc::invalid_path,
        // as every io function answers one (DESIGN 997); the arguments and
        // the environment are text, not paths: invalid_argument
        for (const string* p : {&path, &dir, argv0 ? &*argv0 : nullptr}) {
            if (p && p->contains('\0')) [[unlikely]] {
                return detail::fail(error(errc::invalid_path, "start", *p));
            }
        }
        for (const string& a : args) {
            if (a.contains('\0')) {
                return bad();
            }
        }
        if (env) {
            for (const auto& [k, v] : *env) {
                if (k.empty() || k.contains('=') || k.contains('\0') || v.contains('\0')) {
                    return bad();
                }
            }
        }
        return {};
    }

    auto command::_capture_output() noexcept -> expected<buffer, error> {
        if (out || process) {
            return detail::fail(error(std::make_error_code(std::errc::invalid_argument), "output", path));
        }
        buffer captured;
        out = captured;
        if (!err) {
            _err_capture = buffer();
            err = *_err_capture;
        }
        return captured;
    }

    auto command::_capture_combined() noexcept -> expected<buffer, error> {
        if (out || err || process) {
            return detail::fail(error(std::make_error_code(std::errc::invalid_argument), "combined_output", path));
        }
        buffer captured;
        out = captured;
        err = captured;
        return captured;
    }

    auto command::_captured(expected<void, error> r, const buffer& captured) -> expected<string, error> {
        // the captures let go of, out (and err when it was ours) null again
        // as output() found them: a command kept after the call holds the
        // child's output once, in the string, not in the buffer as well
        out = io::writer();
        if (_err_capture) {
            captured_err = _err_capture->text();
            _err_capture = nullopt;
            err = io::writer();
        }
        if (!r) {
            return detail::fail(r);
        }
        return captured.text();
    }

    void command::_child_end(const file& f) noexcept {
        int flags = ::fcntl(f.fd(), F_GETFL);
        if (flags >= 0) {
            ::fcntl(f.fd(), F_SETFL, flags & ~O_NONBLOCK);
        }
#if defined(F_SETNOSIGPIPE)
        (void)::fcntl(f.fd(), F_SETNOSIGPIPE, 0);
#endif
    }

    auto command::_block_wait() -> expected<void, error> {
        if (!process) {
            return detail::fail(error(errc::process_done, "wait", path));
        }
        auto ended = process.wait();
        if (_copies.empty()) {
            return _finish(std::move(ended), {});
        }
        return _finish(std::move(ended), async::spawn(_await_copies()).wait());
    }

    auto command::_co_wait() noexcept -> async::task<expected<void, error>> {
        if (!process) {
            co_return detail::fail(error(errc::process_done, "wait", path));
        }
        auto ended = co_await process.async_wait();
        co_return _finish(std::move(ended), co_await _await_copies());
    }

    auto command::_block_run() -> expected<void, error> {
        if (auto s = start(); !s) {
            return s;
        }
        return _block_wait();
    }

    auto command::_co_run() noexcept -> async::task<expected<void, error>> {
        if (auto s = start(); !s) {
            co_return s;
        }
        co_return co_await async_wait();
    }

    auto command::_block_output() -> expected<string, error> {
        auto captured = _capture_output();
        if (!captured) {
            return detail::fail(captured);
        }
        auto r = _block_run();
        return _captured(std::move(r), *captured);
    }

    auto command::_co_output() noexcept -> async::task<expected<string, error>> {
        auto captured = _capture_output();
        if (!captured) {
            co_return detail::fail(captured);
        }
        auto r = co_await async_run();
        co_return _captured(std::move(r), *captured);
    }

    auto command::_block_combined_output() -> expected<string, error> {
        auto captured = _capture_combined();
        if (!captured) {
            return detail::fail(captured);
        }
        auto r = _block_run();
        err = io::writer();   // the capture's, as out (_captured)
        return _captured(std::move(r), *captured);
    }

    auto command::_co_combined_output() noexcept -> async::task<expected<string, error>> {
        auto captured = _capture_combined();
        if (!captured) {
            co_return detail::fail(captured);
        }
        auto r = co_await async_run();
        err = io::writer();   // the capture's, as out (_captured)
        co_return _captured(std::move(r), *captured);
    }
}

namespace sgcl::inline v1::io {
    process_state::process_state(const process_state& o) noexcept
    : _pid(o._pid)
    , _status(o._status)
    , _user(o._user)
    , _system(o._system) {
    }

    process_state& process_state::operator=(const process_state& o) noexcept {
        _pid = o._pid;
        _status = o._status;
        _user = o._user;
        _system = o._system;
        return *this;
    }
}

namespace sgcl::inline v1::io {
    auto command::wait() -> expected<void, error> {
        return _block_wait();
    }

    auto command::async_wait() noexcept -> async::task<expected<void, error>> {
        return _co_wait();
    }

    auto command::run() -> expected<void, error> {
        return _block_run();
    }

    auto command::async_run() noexcept -> async::task<expected<void, error>> {
        return _co_run();
    }

    auto command::output() -> expected<string, error> {
        return _block_output();
    }

    auto command::async_output() noexcept -> async::task<expected<string, error>> {
        return _co_output();
    }

    auto command::combined_output() -> expected<string, error> {
        return _block_combined_output();
    }

    auto command::async_combined_output() noexcept -> async::task<expected<string, error>> {
        return _co_combined_output();
    }
}
