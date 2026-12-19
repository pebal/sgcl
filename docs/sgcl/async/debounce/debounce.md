[sgcl](../../README.md) › [async](../README.md) › [debounce](README.md)

# sgcl::async::debounce::debounce

```cpp
template<class F>
debounce(duration wait, F f, const stop_token& stop = stop_token());    // (1)
debounce(const debounce& other) noexcept;                               // (2)
debounce(debounce&& other) noexcept;                                    // (3)
```

1. A debounce of `f`: `f` runs `wait` after the last of a series of calls. A stop of `stop` drops the call pending and
   ends the debounce.
- (2–3) The same debounce as `other`: a copy of its word. A move copies the word too.

## Parameters

| Parameter | Description |
|---|---|
| `wait` | the quiet time after the last call |
| `f` | the function: no arguments, or a coroutine function |
| `stop` | the token whose stop ends the debounce; an empty token, the default, for none |
| `other` | the debounce shared |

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
    async::stop_source quit;
    async::debounce d(1s, [] { println("never"); }, quit.token());
    async::debounce same = d;
    d();
    quit.request_stop();  // the call pending dropped
    println("{} {}", same == d, d.pending());
}
```

Output:

```text
true false
```

## See also

- [operator()](operator_call.md): a call
- [sgcl::async::debounce](README.md)
