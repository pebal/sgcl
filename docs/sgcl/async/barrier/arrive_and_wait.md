[sgcl](../../README.md) › [async](../README.md) › [barrier](README.md)

# sgcl::async::barrier::arrive_and_wait

```cpp
auto arrive_and_wait() noexcept;
```

Arrives and waits for the phase to end: when the participants it expects have all arrived, the last one runs the
completion and every one of them goes on, and the barrier is at its next phase. An
[operation](../operation/README.md): `co_await b.arrive_and_wait()` in a task, which holds no thread while it waits;
`b.arrive_and_wait().wait()` on a thread, which blocks.

## Parameters

None.

## Return value

The operation, nodiscard; carried out, `true` for the last participant to arrive (it ran the completion), `false` for
the others.

## Complexity

Constant: a compare-exchange, and a node of 32 bytes on the phase's round while the others come; the last arrival
makes the next phase's round and wakes everyone.

## Exceptions

What the completion throws, from the call of the last participant, after the others are let go; and
`std::system_error` when its close wakes a waiting task and the wake starts the scheduler's workers, one of which
cannot be started ([README: The rules](../README.md#the-rules), 5). Making the operation throws nothing.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<int> runner(async::barrier start, atomic<int>& ready) {
    ++ready;
    bool last = co_await start.arrive_and_wait();  // nobody goes before all three are here
    co_return last ? 1 : 0;
}

int main() {
    atomic<int> ready = 0;
    async::barrier start(3);
    vector<async::task<int>> runners;
    for (int i : range(3)) {
        runners.push_back(async::spawn(runner(start, ready)));
    }
    int lasts = 0;
    for (auto& r : runners) {
        lasts += r.wait();
    }
    println("{} ready, {} last", ready.load(), lasts);
}
```

Output:

```text
3 ready, 1 last
```

## See also

- [arrive_and_drop](arrive_and_drop.md): an arrival that leaves
- [sgcl::async::barrier](README.md)
