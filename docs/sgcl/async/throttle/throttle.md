[sgcl](../../README.md) › [async](../README.md) › [throttle](README.md)

# sgcl::async::throttle::throttle

```cpp
template<class F>
throttle(duration period, F f, const stop_token& stop = stop_token());    // (1)
throttle(const throttle& other) noexcept;                                 // (2)
throttle(throttle&& other) noexcept;                                      // (3)
```

1. A throttle of `f`: at most one run a `period`, the first call of a period at once and the calls inside it as one
   at its end. A stop of `stop` drops the trailing call pending and ends the throttle.
- (2–3) The same throttle as `other`: a copy of its word. A move copies the word too.

## Parameters

| Parameter | Description |
|---|---|
| `period` | the least time between two runs of the function |
| `f` | the function: no arguments, or a coroutine function |
| `stop` | the token whose stop ends the throttle; an empty token, the default, for none |
| `other` | the throttle shared |

## Complexity

- (1) Constant: the state, and `f` moved into it.
- (2–3) Constant.

## Exceptions

- (1) What the move constructor of `F` throws.
- (2–3) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::throttle t(1s, [] {});
    async::throttle same = t;
    println("{} {}", same == t, t.pending());
}
```

Output:

```text
true false
```

## See also

- [operator()](operator_call.md): a call
- [sgcl::async::throttle](README.md)
