[sgcl](../../README.md) › [async](../README.md) › [throttle](README.md)

# sgcl::async::throttle::operator()

```cpp
void operator()() const;
```

A call: when the period is free, the function runs at once, in a task, and a period starts; when it is taken, the
call waits for the period's end, where one run of the function covers it and every other call made in the period. A
call after the stop of the token does nothing.

## Parameters

None.

## Return value

None.

## Complexity

Constant: an atomic add and a look at the period; a compare-exchange and a task for a leading call, the start of the
timer task for the first trailing call of a period.

## Exceptions

`std::system_error` when a task the call starts must start the scheduler's workers and a thread cannot be started
([README: The rules](../README.md#the-rules), 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::manual_clock clock;
    clock.install();
    atomic<int> runs = 0;
    async::event ran;
    async::throttle t(100ms, [&runs, ran] {
        ++runs;
        ran.set();
    });
    t();   // leading: at once
    ran.wait();
    t();
    t();   // inside the period: one run at its end
    println("{} {}", runs.load(), t.pending());
}
```

Output:

```text
1 true
```

## See also

- [cancel](../mixin/pacer/cancel.md): the trailing call dropped
- [sgcl::async::throttle](README.md)
