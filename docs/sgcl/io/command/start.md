[sgcl](../../README.md) › [io](../README.md) › [command](README.md)

# sgcl::io::command::start

```cpp
expected<void, error> start();
```

Starts the child and returns without waiting for it, Go's `Cmd.Start`. What the system takes as C strings is
checked first: a NUL in `path`, an argument, `argv0`, `dir` or a variable of `env`, and a key of `env` that is empty
or holds `=` (a key `A=B` set to `v` would set `A`), are refused. Then the program is found: a name without a `/` is
looked up in `PATH` by [look_path](../look_path.md) and `path` becomes what it found, while `argv[0]` stays the name
as given; a path is checked to be an executable file, a relative one under `dir` when `dir` is set, since the child
runs it after it changed there (Go: "relative to Dir"). Then the streams are arranged (a descriptor of its own for
each stream that has one, a pipe and a task for the others, the null device for the empty ones), `dir`, `env` and
`set_pgid` applied, and the child made with `posix_spawn`, or by a `fork` where `posix_spawn` cannot make it
([command](README.md)). The tasks that copy between the streams and the pipes run from then on, as Go's goroutines
do, and when `stop` can be requested a task watches it to kill the child.

`process` holds the child after the call. A command starts once: a second `start()` is an error, and every child is
a command of its own.

## How it works

A child made by a `fork` (one that gets back the limit of open files the runtime raised at its start, and on macOS
a child on a [pty](../pty/README.md)) makes only system calls up to its `exec`, and the call returns when that
`exec` has replaced the child's program, or, when a step before it or the `exec` failed, when the child has ended,
with that step's `errno`. On macOS the calling thread waits for either as [wait](wait.md) waits: the collector
reads its stack only down to the stack pointer it published as the wait began, so what its earlier, deeper calls
left lower on its stack keeps nothing alive meanwhile ([the rules of core](../../core/README.md#the-rules), rule 1).
On Linux the child is made by a `vfork`, which holds the calling thread until the child's `exec` or its end, before
that wait begins: for that short time, the child making only system calls, the collector reads the thread's stack as
it reads a running thread's. The wait then returns at once, or after a moment, parked: the thread goes on when the
child gives back the memory they shared, a little before its `exec` is complete or, after a failure, before the
ended child can be reaped.

## Parameters

None.

## Return value

Nothing, or the [error](../error/README.md):

- `errc::not_found` when no executable of the name is found (operation `look_path`);
- [errc::invalid_path](../errc.md) for a NUL in `path`, `dir` or `argv0`, a path the system would end there
  (operation `start`, the path the one holding it), nothing started;
- `invalid_argument` for a NUL in an argument or a variable of `env`, which are text and not paths, or a key of `env`
  refused above (operation `start`, the path the program), nothing started;
- `errc::process_done` when the command was started already (operation `start`);
- the error of a pipe or of the descriptors arranged for the child;
- the `errno` of `posix_spawn`, or of the `fork` and the failed step of its child, in the system category
  (operation `start`, the path the program).

## Complexity

Linear in the number of arguments and of variables of `env`, plus the spawn of a process.

## Exceptions

`std::system_error` when a task the call starts (a copying task, the watcher of `stop`) must start the scheduler's
workers and a thread cannot be started ([async: The rules](../../async/README.md#the-rules), 5): it comes after the
start is complete, the child running and every copying task and the watcher started, each queued for the workers'
next start, and in place of the result; `process` holds the child, and [wait](wait.md) collects it.

## Notes

The child's end of a pipe made by [stdin_pipe](stdin_pipe.md) and the others is closed in the program by the call:
the child has it.

A stream with a descriptor reaches the child as a descriptor of the same open file, duplicated while the stream holds
its own, so that a close of the stream on another thread cannot hand the number to another file first. The three are
made in any order without one overwriting another's source: `out` set to the program's `stderr` and `err` to its
`stdout` swap them. An open file in non-blocking mode (an end of [pipe](../pipe.md), a FIFO, a socket, a serial port)
is put in blocking mode first, as Go's `File.Fd()` puts it: the mode belongs to the open file, which the child shares,
and a child's read or write would fail with `EAGAIN`. The program's [file](../file/README.md) over it is served by the
blocking pool from then on (`is_nonblocking()` is `false`), also when the call fails after its streams were arranged.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::command cmd("/bin/sh", "-c", "exit 0");
    if (auto r = cmd.start(); r) {
        println("{} {}", bool(cmd.process), cmd.path);
    }
    cmd.wait();
    println("{}", cmd.start().error().message());

    io::command missing("no-such-program");
    println("{}", missing.start().error().message());
}
```

Output:

```text
true /bin/sh
start /bin/sh: process already finished
look_path no-such-program: executable file not found in PATH
```

## See also

- [wait](wait.md): waits for the child to end
- [run](run.md): the start and the wait in one call
- [sgcl::io::command](README.md)
