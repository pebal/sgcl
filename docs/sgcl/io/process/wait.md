[sgcl](../../README.md) › [io](../README.md) › [process](README.md)

# sgcl::io::process::wait, async_wait

```cpp
expected<process_state, error> wait() const;                       // (1)
async::task<expected<process_state, error>> async_wait() const;    // (2)
```

Waits for the process to end and returns how it ended, Go's `Process.Wait`. The process is waited for once: a second
wait, or one after [release](release.md), is refused. This is the wait of the process alone; a
[command](../command/README.md)'s [wait](../command/wait.md) waits for it through this one and also joins the tasks that
serve its pipes.

1. Waits on the calling thread, `wait4`, which gives the status and the times of the process.
2. The same as a task: the end is waited for on the [reactor](../../async/exited.md), `async::exited(pid)`, no
   thread held meanwhile, and the status collected once it came.

## How it works

In (1) the thread blocked in `wait4` is read by the collector only down to the stack pointer it published as the call
began, so what its earlier, deeper calls left lower on its stack keeps nothing alive for the length of the wait ([the
rules of core](../../core/README.md#the-rules), rule 1).

## Parameters

None.

## Return value

How the process ended, a [process_state](../process_state/README.md), or the [error](../error/README.md): `errc::process_done`
for a second wait or one after the release, else the `errno` of `wait4`; the operation is `wait`. A failure status
is no error here: it is in the state.

## Complexity

The time of the process.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task is made.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<void> watch(io::process p) {
    auto ended = co_await p.async_wait();
    println("{}", ended->to_string());
}

int main() {
    io::command three("sh", "-c", "exit 3");
    three.start();
    async::run(watch(three.process));
    println("{}", three.process.wait().error().message());
}
```

Output:

```text
exit status 3
wait: process already finished
```

## See also

- [command::wait](../command/wait.md): the wait of a command, its pipes joined
- [process_state](../process_state/README.md): how the process ended
- [sgcl::io::process](README.md)
