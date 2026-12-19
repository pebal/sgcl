//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/channel.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/detail/fork_lock.h>   // IWYU pragma: keep (header_budget: no other header of sgcl/ includes it, nothing here uses it)
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/path.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/stream.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/resource_limit.h>
#include <sgcl/core/string.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/io/writer.h>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <spawn.h>
#include <pthread.h>
#include <string>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

extern char** environ;

namespace sgcl::inline v1::io {
    // Running a program: what Go's os/exec has, in the shapes of the
    // library. A `command` is a value — the program, its arguments and
    // what it is given (a directory, an environment, three streams),
    // set by name in any order after the constructor, as the fields of
    // exec.Cmd — that start() runs and wait() collects; run() is the
    // two, output() the two with the standard output captured. The
    // program's streams are the library's: a `file` in `in`, `out` or
    // `err` is inherited as a descriptor, any other reader or writer is
    // served through a pipe by a task that copies (Go's goroutines), a
    // null pointer is the null device. A child started is a `process`
    // (Go's os.Process): its id, a signal, a wait; a child ended is a
    // `process_state`: its exit code, its signal, its times.
    //
    // The child is made with posix_spawn: a fork of a process with the
    // collector's threads would hold their locks in a child that has none
    // of them. Where posix_spawn cannot make the child as it has to be (a
    // child that gets back the limit of open files the runtime raised, a
    // child on a terminal on macOS) it is made by a fork whose child makes
    // only system calls up to its exec (Spawn::_spawn_forked). Its exit is
    // waited for on the reactor (exited(pid): kqueue's EVFILT_PROC here, a
    // pidfd on Linux), so wait() holds no thread while the child runs, as
    // Go 1.23 waits on Linux; wait() from a thread is waitpid.
    class process;
    class command;

    namespace detail {
        class PtyState;
        class ProcessState;
        struct ProcessAccess;
    }

    // What a process ended as: Go's os.ProcessState, a value made by wait()
    class process_state {
    public:
        process_state() noexcept = default;

        // Copied field by field, not as bytes: a trivially copyable value
        // would make optional<process_state> trivially copyable, and a
        // command moved off a stack would carry the stack's garbage in
        // the storage of its empty `state` into a managed object, where
        // the collector's debug check would take a stale word for a
        // pointer
        SGCL_API process_state(const process_state& o) noexcept;

        SGCL_API process_state& operator=(const process_state& o) noexcept;

        // The process id
        SGCL_INLINE_HOT int pid() const noexcept {
            return _pid;
        }

        // Whether it ended by exiting (not by a signal)
        SGCL_INLINE_HOT bool exited() const noexcept {
            return WIFEXITED(_status);
        }

        // The exit code; -1 when it did not exit (ended by a signal)
        SGCL_INLINE_HOT int exit_code() const noexcept {
            return exited() ? WEXITSTATUS(_status) : -1;
        }

        // Exited with 0
        SGCL_INLINE_HOT bool success() const noexcept {
            return exited() && WEXITSTATUS(_status) == 0;
        }

        // Ended by a signal, and which
        SGCL_INLINE_HOT bool signaled() const noexcept {
            return WIFSIGNALED(_status);
        }

        SGCL_INLINE_HOT int signal() const noexcept {
            return signaled() ? WTERMSIG(_status) : 0;
        }

        // The CPU time of the process in user and in kernel mode
        SGCL_INLINE_HOT std::chrono::microseconds user_time() const noexcept {
            return _user;
        }

        SGCL_INLINE_HOT std::chrono::microseconds system_time() const noexcept {
            return _system;
        }

        // "exit status 1", "signal: killed", "signal: segmentation fault
        // (core dumped)": what Go's String says. The name of the signal is
        // the system's description of it as Go writes it: the first letter
        // small unless the second is a capital too ("EMT trap", "I/O
        // possible", "CPU time limit exceeded"), without the number macOS
        // adds ("Killed: 9"); one the system does not name is "signal 34"
        SGCL_API string to_string() const noexcept;

    private:
        friend class detail::ProcessState;

        SGCL_API static std::string _signal_name(int sig) noexcept;

        SGCL_API process_state(int pid, int status, const rusage& usage) noexcept;

        int _pid = 0;
        int _status = 0;
        std::chrono::microseconds _user{};
        std::chrono::microseconds _system{};
    };

    // A running child: Go's os.Process. Made by command::start(); waited
    // for once, from a thread or a task; signalled while it runs. Its
    // destructor waits for nothing (a wait in a destructor blocks the
    // sweep) and releases nothing: a child never waited for stays a
    // zombie until the program ends, as everywhere.
    //
    // The state of a process, the object its handles share (io::process
    // below).
    namespace detail {
    class ProcessState;   // src/io/exec_state.h (the library's alone)
    }

    // A running child as a handle: Go's os.Process, one tracked word to
    // the state above, copied and passed by value, the copies one process.
    // Made by command::start() (command's `process`, empty until then:
    // `!c.process`); on an empty handle operator bool and == work, every
    // other operation throws std::logic_error at the call (DESIGN 780). A handle is a tracked word: on a stack, in a task, in a
    // managed object; in a global or a std container, a root_ptr to it.
    class process final {
    public:
        process() noexcept = default;

        SGCL_API int pid() const;

        // A signal to the process: errc::process_done once it was waited
        // for or released (its id may be another process's by then); a
        // signal while a wait is in progress is what ends the wait
        SGCL_API expected<void, error> signal(int sig) const;

        // SIGKILL: the process ends, now
        SGCL_API expected<void, error> kill() const;

        // The process's end and how it ended (waitpid); a second wait, or
        // one after release(), is errc::process_done. `p.wait()` on this
        // thread, `co_await p.async_wait()` in a task
        SGCL_API expected<process_state, error> wait() const;

        SGCL_API async::task<expected<process_state, error>> async_wait() const;

        // The process let go of without a wait: its resources are the
        // system's once it ends, and this object answers nothing more
        [[nodiscard]] SGCL_API expected<void, error> release() const;

        // Whether this handle holds a process (command's, after start())
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_state;
        }

        // The same process: the same state
        SGCL_INLINE_HOT friend bool operator==(const process& a, const process& b) noexcept {
            return a._state == b._state;
        }

    private:
        friend struct detail::ProcessAccess;

        SGCL_INLINE_HOT explicit process(tracked_ptr<detail::ProcessState> state) noexcept
        : _state(std::move(state)) {
        }

        SGCL_API detail::ProcessState& _get() const;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT process(sgcl::detail::FromWord, const tracked_ptr<detail::ProcessState>& w) noexcept
        : _state(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::ProcessState>& _handle_word() noexcept {
            return _state;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::ProcessState>& _handle_word() const noexcept {
            return _state;
        }

        tracked_ptr<detail::ProcessState> _state;
    };

    namespace detail {
        // The handle over a new child, for command::start
        struct ProcessAccess {
            SGCL_API static process make(int pid) noexcept;
        };
    }

    // The executable a name stands for: the name itself when it holds a
    // separator and names an executable file, else the first executable
    // file of that name in the directories of PATH; errc::not_found for
    // none. Go's exec.LookPath, with its ErrDot: a file found through an
    // entry that is not an absolute directory (an empty entry, ".", "bin")
    // is the current directory's, and is not_found, as is any name when
    // PATH is unset or empty, which has no entry at all; a program run by a
    // bare name never comes from the working directory, which may be one
    // anybody writes to (audit io-slog 4). A name with a NUL inside is
    // errc::invalid_path, as every io function answers a path the system
    // would cut at the NUL (DESIGN 997)
    SGCL_API expected<string, error> look_path(const string& file) noexcept;

    // A program to run: Go's exec.Cmd. The constructor takes the name
    // and the arguments (exec.Command); the rest is set by name, in any
    // order, before start(). A value: on a stack or inside a managed
    // object (it holds the streams and the process through tracked
    // pointers); moved, not copied, since it owns the tasks that serve
    // its pipes. What start() sets stays for reading: process, and
    // after wait() state.
    // rules-lint: ok a value, not a handle (its page): the async_ forms run from a task on a
    // command in its frame, or on a command make_tracked made or a managed object holds; a
    // thread calls wait(), run(), output(), combined_output() (H1, DESIGN 866, 873)
    class command {
    public:
        // The program and its arguments, not counting argv[0], which is
        // the name as given (argv0 changes it). A name without a
        // separator is looked up in PATH by start() (look_path), and path
        // is the result then.
        template<class... Args>
        requires (std::is_convertible_v<const Args&, string> && ...)
        SGCL_INLINE_HOT explicit command(const string& name, const Args&... arguments) noexcept((detail::PlainText<Args> && ...))
        : path(name)
        , args{string(arguments)...} {
        }

        SGCL_API command(const string& name, vector<string> arguments) noexcept;

        command(command&&) noexcept = default;
        command& operator=(command&&) noexcept = default;

        string path;                               // the program: as given, then what look_path found
        vector<string> args;                       // the arguments after the program's name
        optional<string> argv0;                    // argv[0] when not the name as given
        optional<vector<pair<string, string>>> env;   // the environment: nullopt is the program's own, inherited; a list is the child's whole environment
        string dir;                                // the working directory; empty is the program's own
        io::reader in;                    // standard input: a file inherited as a descriptor, another reader copied through a pipe by a task, null the null device
        io::writer out;                   // standard output: the same; the same object in out and err gets one pipe
        io::writer err;                   // standard error
        bool set_pgid = false;                     // the child a process group of its own (Setpgid): a signal to -pid reaches it and its children
        async::stop_token stop;                           // the child killed when the stop is requested (Go's CommandContext with the default Cancel)
        duration wait_delay = duration::zero();    // wait() gives the copying tasks this long after the child ended (or the stop came) before closing the pipes; zero waits for them (Go's WaitDelay)

        io::process process;                       // the child, once started (empty until then)
        optional<process_state> state;             // how it ended, once waited for
        string captured_err;                       // output(): what the child wrote to standard error when err was null (Go's ExitError.Stderr)

        // The child started: the program found, the streams arranged, the
        // process made with posix_spawn. Once: a second start is an error.
        // A NUL in the path, argv0 or dir (which the system would cut there)
        // is errc::invalid_path, as every io function answers such a path
        // (DESIGN 997); a NUL in an argument or the environment, and a key
        // of the environment that is empty or holds '=' (which would set
        // another variable), are invalid_argument (audit io-slog 22). A
        // relative path with a separator is the child's, after it changed
        // to dir (Go: "relative to Dir"), and is looked for there.
        SGCL_API expected<void, error> start();

        // The child waited for, on the calling thread: its state kept in
        // `state`, the copying tasks joined (within wait_delay when set),
        // the pipes closed. A child that ended with a failure status is
        // errc::exit_status (the code in state), as Go's ExitError.
        // `c.wait()` on this thread, `co_await c.async_wait()` in a task
        SGCL_API expected<void, error> wait();

        SGCL_API async::task<expected<void, error>> async_wait() noexcept;

        // start() and wait()
        // `run(...)` on this thread, `co_await async_run(...)` in a task
        SGCL_API expected<void, error> run();

        SGCL_API async::task<expected<void, error>> async_run() noexcept;

        // run() with the standard output captured and returned; when err
        // is null, the standard error is captured too, into captured_err,
        // for the message of a failure. out must be null.
        // `output(...)` on this thread, `co_await async_output(...)` in a task
        SGCL_API expected<string, error> output();

        SGCL_API async::task<expected<string, error>> async_output() noexcept;

        // run() with the standard output and error captured together, in
        // the order the child wrote them. out and err must be null.
        // `combined_output(...)` on this thread, `co_await async_combined_output(...)` in a task
        SGCL_API expected<string, error> combined_output();

        SGCL_API async::task<expected<string, error>> async_combined_output() noexcept;

        // A pipe to the child's standard input (output, error), the
        // program's end returned, before start(): what is written there
        // the child reads. wait() closes the program's end of an input
        // pipe once the child ended; the output pipes are read to their
        // end before wait() (a wait first may block the child on a full
        // pipe). Go's StdinPipe, StdoutPipe, StderrPipe.
        SGCL_API expected<file, error> stdin_pipe() noexcept;

        SGCL_API expected<file, error> stdout_pipe() noexcept;

        SGCL_API expected<file, error> stderr_pipe() noexcept;

    private:
        // What start() builds for posix_spawn: the argument and
        // environment vectors, the file actions (the three descriptors,
        // the directory), the attributes, and the pipes with their tasks
        friend struct Spawn;

        struct Spawn {
            SGCL_API Spawn(command& c, const string& given) noexcept;

            SGCL_API ~Spawn();

            SGCL_API expected<void, error> arrange() noexcept;

            SGCL_API void close_child_ends() noexcept;

            // The child made: posix_spawn with the actions arranged, its
            // pid in `pid`; 0 or the error's errno. A fork (_spawn_forked)
            // where posix_spawn cannot make the child as it has to be: a
            // child on a terminal, on macOS; a child that gets back the
            // limit of open files the runtime raised (resource_limit.h),
            // for which posix_spawn has no attribute
            // The child made under the fork lock held exclusively
            // (detail/fork_lock.h; the fork's own in _spawn_forked): no
            // descriptor of another thread is between its making and its
            // close-on-exec flag meanwhile. macOS's posix_spawn needs none:
            // its child keeps only what the actions name
            // (POSIX_SPAWN_CLOEXEC_DEFAULT)
            SGCL_API int spawn(int& pid) noexcept;

            // The file actions as plain steps too, in their order: what the
            // child of _spawn_forked replays
            struct Step {
                enum Kind : uint8_t { dup, inherit, open_terminal, chdir } kind;
                int fd;        // dup's source, inherit's descriptor
                int target;    // dup's and open_terminal's
            };

            command& cmd;
            const string& name;            // the name as given, argv[0] unless argv0
            posix_spawn_file_actions_t actions;
            posix_spawnattr_t attr;
            std::vector<std::string> argv_storage;
            std::vector<std::string> env_storage;
            std::vector<char*> argv;
            std::vector<char*> envp;
            int null_fd = -1;
            std::vector<int> held;         // descriptors of the child's streams made here (_own), above 2, close-on-exec, closed after the spawn
            vector<file> child_ends;       // the child's ends of the pipes, closed here after the spawn
            vector<file> parent_ends;      // the program's ends, closed by wait
            vector<async::task<expected<void, error>>> copies;   // the tasks copying between a stream and a pipe
            std::vector<Step> steps;       // the file actions as steps

        private:
            // A child made by fork. On macOS a child on a pseudo-terminal:
            // its kernel runs a spawn's file actions before
            // POSIX_SPAWN_SETSID (measured: the terminal opened by the
            // actions is no controlling terminal of the session made after
            // them, /dev/tty does not open in the child, and only a program
            // that opens its terminal again of its own accord, as bash does,
            // gets one), and posix_spawn has no action that makes one. On
            // every system a child that gets back the soft limit of open
            // files the runtime raised (`files`): posix_spawn has no
            // attribute for a resource limit. Such a child is made the way
            // Go makes every child: a fork (vfork on Linux, which copies no
            // page tables, Go's CLONE_VFORK; on macOS vfork is fork: measured,
            // the child's writes are its own), and in the child nothing but
            // system calls up to the exec — no lock, no allocation, no code
            // of the library or of the collector's, so that the locks of the
            // threads the child has none of, the reason the library does not
            // fork otherwise, are never reached. The child of a terminal:
            // every signal back to its default and none blocked (this
            // thread's blocked from the fork to its return, so that no
            // handler of the program's runs in the child), a session of its
            // own, the file actions replayed, the terminal's first open made
            // its controlling terminal (TIOCSCTTY), the directory, the exec.
            // Any other child: a signal the program catches back to its
            // default (as the exec would make it, before the mask is opened
            // again: no handler of the program's runs in the child), the
            // mask of this thread as posix_spawn would leave it, its own
            // process group when set_pgid asks, the limit of open files, the
            // actions, the exec. The errno of a step that fails comes back
            // through a close-on-exec pipe, which an exec that succeeds closes
            // empty. A descriptor the program made without close-on-exec is
            // inherited (the library's all carry it), as in Go's os/exec,
            // where posix_spawn's child gets the three alone (Apple's
            // POSIX_SPAWN_CLOEXEC_DEFAULT).
            SGCL_API int _spawn_forked(int& pid, const sgcl::detail::os::ResourceLimit* files) noexcept;

            SGCL_API int _null() noexcept;

            // A descriptor of a stream's own for the child, made from the
            // stream's while the stream holds it (StreamDescriptor::dup: a
            // close of the stream meanwhile cannot give the number to
            // another file before the spawn, audit io-slog 19), above 2 and
            // close-on-exec, kept in `held` until the spawn is made; the
            // pty's terminal by its number (the child opens it by its
            // name). An open file in non-blocking mode (an io::pipe end, a
            // FIFO io::open made off macOS, a socket, a serial port, another pty's
            // master) is put in blocking mode, as Go's File.Fd() puts it: the
            // mode is the open file's, which the child shares, and its reads
            // and writes would fail with EAGAIN (audit io-slog 7); a file of
            // the library switches itself to the blocking pool then
            // (dup_for_child), and stays there when start() fails later;
            // another stream's mode is changed by StreamDescriptor. -1
            // when the stream has no descriptor (closed meanwhile too), -2
            // and errno when the dup fails
            template<class S>
            int _own(const S& stream) noexcept {
                const int fd = stream.fd();
                if (fd < 0) {
                    return -1;
                }
                if (fd == cmd._terminal_fd) {
                    return fd;
                }
                const int own = detail::StreamDescriptor::dup(stream);
                if (own < 0) {
                    return errno == EBADF ? -1 : -2;   // closed meanwhile: as one without a descriptor
                }
                held.push_back(own);
                return own;
            }

            // The child's descriptor `target` from a reader: the null
            // device, a file's own descriptor (_own), or the read end of a
            // pipe whose write end a task feeds from the reader
            SGCL_API expected<void, error> _input(const io::reader& r, int target) noexcept;

            // The same from a writer: the write end of a pipe whose read
            // end a task drains into the writer
            SGCL_API expected<void, error> _output(const io::writer& w, int target) noexcept;

            // The child's working directory: the POSIX-2024 action where
            // the SDK has it (macOS 26), the _np form before it (macOS
            // 10.15, glibc 2.29)
            SGCL_API int _addchdir(const char* dir) noexcept;

            // The child's descriptor `target` made from fd: a dup2 in the
            // child, which also lifts the close-on-exec flag every
            // descriptor of the library carries; a descriptor that is its
            // own target (the program's stdin as the child's) is marked
            // inherited instead. The steps run in turn, so a source among
            // 0..2 that is not its own target (the null device or a pipe
            // end the system gave a low number, the program having closed
            // one of its three) is moved above 2 first: an earlier step may
            // have made another stream at that number (audit io-slog 5;
            // Go's first pass)
            SGCL_API expected<void, error> _dup(int fd, int target) noexcept;

            // The error of a copy is the wait's, after the exit status, as
            // Go's Wait gives it; a write to the input of a child that ended
            // without reading it all (EPIPE) is none, as in Go
            SGCL_API static async::task<expected<void, error>> _copy_in(io::reader from, file to) noexcept;

            SGCL_API static async::task<expected<void, error>> _copy_out(io::writer to, file from) noexcept;
        };

        // The stop requested: the child killed, unless it ended first
        SGCL_API static async::task<void> _watch_stop(io::process p, async::stop_token stop, tracked_ptr<async::detail::ChannelState<void>> done) noexcept;

        // What the copying tasks came to: the wait's own error
        // (errc::wait_delay) and the first error of a copy, which _finish
        // gives after the exit status. Handed back as the task's result,
        // not kept in a member: the task runs on a worker, and the command
        // may lie on the waiting thread's stack
        struct CopiesEnded {
            expected<void, error> waited;
            optional<error> failed;
        };

        // The copying tasks awaited, within wait_delay when set: past
        // it the program's pipe ends are closed, which ends them, and
        // the wait reports errc::wait_delay
        SGCL_API async::task<CopiesEnded> _await_copies() noexcept;

        SGCL_API expected<void, error> _finish(expected<process_state, error> ended, CopiesEnded copies) noexcept;

        // What start() refuses before anything is made: a NUL where the
        // system takes a C string (it would cut the text there), a key of
        // the environment that is empty or holds '=' (a key "A=B" set to v
        // is "A=B=v", the variable A); invalid_argument naming the path
        SGCL_API expected<void, error> _valid() const noexcept;

        SGCL_API expected<buffer, error> _capture_output() noexcept;

        SGCL_API expected<buffer, error> _capture_combined() noexcept;

        SGCL_API expected<string, error> _captured(expected<void, error> r, const buffer& captured);

        // A pipe end the child will read or write: blocking, and its
        // writes raising SIGPIPE, as a program expects its standard
        // streams (pipe() makes both ends non-blocking for the reactor and
        // free of SIGPIPE; the flags are the end's own, the program's end
        // keeps them)
        SGCL_API static void _child_end(const file& f) noexcept;

        friend class detail::PtyState;
        string _terminal;            // pty::start: the terminal's path, opened in the child as its controlling terminal
        int _terminal_fd = -1;       // and the program's descriptor of it, which the child's streams that are the terminal carry

        vector<file> _child_ends;    // the child's ends of the pipes made by stdin_pipe and the others, closed by start() after the spawn
        vector<file> _pipes;         // the program's ends of the pipes start() made
        vector<async::task<expected<void, error>>> _copies;   // the tasks copying to and from them
        tracked_ptr<async::detail::ChannelState<void>> _done;         // closed by wait: the stop watcher ends
        optional<buffer> _err_capture;            // output(): the standard error, when not given

        // the two halves of the operations above: a thread's and a task's
        SGCL_API expected<void, error> _block_wait();

        SGCL_API async::task<expected<void, error>> _co_wait() noexcept;

        SGCL_API expected<void, error> _block_run();

        SGCL_API async::task<expected<void, error>> _co_run() noexcept;

        SGCL_API expected<string, error> _block_output();

        SGCL_API async::task<expected<string, error>> _co_output() noexcept;

        SGCL_API expected<string, error> _block_combined_output();

        SGCL_API async::task<expected<string, error>> _co_combined_output() noexcept;
    };
}
