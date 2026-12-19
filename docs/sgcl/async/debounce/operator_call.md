[sgcl](../../README.md) › [async](../README.md) › [debounce](README.md)

# sgcl::async::debounce::operator()

```cpp
void operator()() const;
```

A call: the function runs `wait` from now, unless another call comes before, which starts the wait again. The first
call of a round starts the timer task; the others only move its deadline. A call after the stop of the token does
nothing.

## Parameters

None.

## Return value

None.

## Complexity

Constant: a store and an atomic add, and the start of the timer task for the first call of a round.

## Exceptions

`std::system_error` when the start of the timer task must start the scheduler's workers and a thread cannot be
started ([README: The rules](../README.md#the-rules), 5).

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
    async::debounce d(100ms, [&runs, ran] {
        ++runs;
        ran.set();
    });
    d();
    clock.advance(60ms);
    d();                    // the wait starts again
    clock.advance(60ms);    // 120 ms after the first call, 60 after the second
    println("{}", runs.load());
    clock.advance(40ms);
    ran.wait();
    println("{}", runs.load());
}
```

Output:

```text
0
1
```

## See also

- [cancel](../mixin/pacer/cancel.md): the call pending dropped
- [sgcl::async::debounce](README.md)
