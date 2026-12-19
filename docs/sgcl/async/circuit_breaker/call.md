[sgcl](../../README.md) › [async](../README.md) › [circuit_breaker](README.md)

# sgcl::async::circuit_breaker::call

```cpp
template<class F>
auto call(F f) const;                  // (1)
template<class F, class P>
auto call(F f, P is_failure) const;    // (2)
```

Calls `f` through the breaker: refused at once with [circuit_open](../circuit_open/README.md) when the circuit is open,
or half-open with its trial calls taken; otherwise called, timed when slow calls are counted, and its outcome counted
in the window, which may open the circuit or, for a trial, close it.

- `f` returns `R`: the call is synchronous and gives `expected<R, circuit_open>`, the result of `f` in it, or the
  refusal.
- `f` is a coroutine function giving `task<R>`: the call gives `task<expected<R, circuit_open>>`, awaited as any task
  (`co_await b.call(f)` in a task, `.wait()` on a thread); the circuit is asked when the task starts.
- (1) A failure is an `R` that is an `expected` holding an error, or an exception, which comes out of the call after
  it is counted; any other result is a success.
- (2) `is_failure(r)` says what fails: a result of any type, an HTTP status of 503 that is a value, not an error.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the call: a function, or a coroutine function, of no arguments |
| `is_failure` | `bool(const R&)`: whether a result is a failure |

## Return value

`expected<R, circuit_open>`, or a task of it: the result of `f`, or `circuit_open` when the call was refused.

## Complexity

What `f` costs, one atomic load before it, two reads of the clock when slow calls are counted, and the lock for the
window after it.

## Exceptions

- What `f` and `is_failure` throw, counted as a failure first.
- What the `on_change` of the options throws when the call changes the state: at its start (the end of the open
  state), with `f` not called and nothing counted; at its end, with the call counted once and its result lost.

The breaker stays usable after either.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::circuit_breaker http({.window = 2, .minimum_calls = 2});
    auto is_5xx = [](int status) { return status >= 500; };
    for (int status : {503, 500, 200}) {
        auto r = http.call([status] { return status; }, is_5xx);
        println("{}", r ? to_string(*r) : r.error().message());
    }
    auto t = http.call([]() -> async::task<int> { co_return 200; });
    println("{}", t.wait().has_value());
}
```

Output:

```text
503
500
the circuit is open
false
```

## See also

- [allows](allows.md): whether a call would go through
- [retry](../retry.md): attempts around the calls
- [sgcl::async::circuit_breaker](README.md)
