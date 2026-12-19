[sgcl](../../README.md) › [async](../README.md) › [task](README.md)

# sgcl::async::task\<T\>::destroy

```cpp
void destroy() noexcept;
```

Destroys a task that never started or is done, and lets go of one that started and is not done, as
[detach](detach.md) does. Either way the task object is empty and [done](done.md) after the call; on an empty task
`destroy()` does nothing.

A task that never started, or one that is done, is destroyed in the call: the destructors of its parameters and
promise run on the calling thread (a task that is done destroyed its locals at its end), and the frame's memory goes
to the collector. A task never started never runs.

A task that started and is not done (queued, running, waiting on anything, or driven by hand with
[resume](resume.md) and suspended) is let go of: it runs on to its end wherever it waits, and destroys its frame
itself there. Whatever can wake it holds its frame, so nothing resumes a destroyed coroutine. Letting go is not
cancelling: what the task does after its wait, it still does, and a task that is to end early is given a
[stop_token](../stop_token/README.md). A task driven by hand that nobody resumes again is abandoned: its frame is
unreachable, the collector destroys it, and the destructors of its locals and parameters run once, on a collector's
thread ([task](README.md#rules)). A coroutine stepped by hand whose locals are to be destroyed in the call is a
[generator](../../core/generator/README.md).

In a destructor the collector runs (a managed object's, or a local of an abandoned frame), a task whose frame dies in
the same sweep is only let go of, as the task's destructor does: the sweep destroys its coroutine.

## How it works

The call looks at whether the task started and whether it is done. A task that never started was never handed to a
queue or a waiter, so its object is the only holder of its frame, and the coroutine is destroyed at once. A task that
is done has handed on its awaiter and left its frame, after a wait for its thread to leave its final suspension; it
is destroyed at once too. A task that started and is not done is held by whatever can resume it (the queue of the
ready, the list of what it waits for, a timer); the call gives up the object's hold, as
[detach](detach.md) does, and the task's own end destroys the frame. A task that ends between the look and the
letting go is destroyed by the call after all, once. No allocation and no system call; the destructors of a task
let go of run later, on the thread that ends it.

## Parameters

None.

## Return value

None.

## Complexity

- Never started: the destructors of the coroutine's parameters and promise.
- Done: the same, after a wait for its thread to leave its final suspension, a few instructions unless the system
  took that thread off its core there.
- Started and not done: one atomic operation; the destructors run later, at the task's end.

## Exceptions

None. What a task destroyed in the call threw is dropped with it. An exception a task let go of throws later, which
nobody reads, goes to [on_unhandled](../on_unhandled.md)'s handler on the thread that ends the task, as for
[detach](detach.md).

## Example

A task that never started is destroyed in the call:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Noisy {
    bool owner = true;
    Noisy() = default;
    Noisy(Noisy&& o) noexcept {
        o.owner = false;
    }
    ~Noisy() {
        if (owner) {
            println("the parameter destroyed");
        }
    }
};

async::task<int> never_run(Noisy n) {
    println("never printed");
    co_return 1;
}

int main() {
    async::task<int> t = never_run(Noisy());
    println("made");
    t.destroy();
    println("{}", t.done());
}
```

Output:

```text
made
the parameter destroyed
true
```

A task that started is let go of, not cancelled: it runs on after its wait.

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> doubler(async::channel<int> in, async::channel<int> out) {
    auto v = co_await in.receive();
    println("received {}", *v);
    co_await out.send(*v * 2);
}

int main() {
    async::channel<int> in;
    async::channel<int> out;
    auto t = async::spawn(doubler(in, out));
    t.destroy();  // waiting on in: let go of
    println("{}", t.done());

    in.send(7).wait();
    println("{}", *out.receive().wait());
}
```

Output:

```text
true
received 7
14
```

## See also

- [detach](detach.md): lets go of a task that runs or waits
- [generator](../../core/generator/README.md): a coroutine stepped by hand, destroyed where it stands
- [frame_ptr::destroy](../../core/frame_ptr/destroy.md): what destroys a task that never started or is done
- [on_unhandled](../on_unhandled.md): what becomes of what a task let go of throws
- [sgcl::async::task\<T\>](README.md)
