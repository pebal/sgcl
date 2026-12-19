[sgcl](../../README.md) › [async](../README.md) › [family](README.md)

# sgcl::async::family::pacer

```cpp
#include <sgcl/async/family.h>   // or <sgcl/async.h>

namespace sgcl::async::family {
    struct pacer;  // a call, pending() -> bool, cancel(); all const
}
```

The family of the calls paced on the module's clock: whatever puts a function off or thins it by its own rule when
it is called, says whether a call waits for its time and drops that call, and declares the family in one line. Its
members are [debounce](../debounce/README.md), which runs the function once the calls stop coming, and
[throttle](../throttle/README.md), which runs it at most once a period. The rule, the clock's wait and the task that
runs the function are the member's. The family is static: a function over it takes the full class and calls its
operations through its own type.

## Contract

What a function over `const req::declares<async::family::pacer> auto&` may call: all three on a `const` object,
since a member is a handle whose operations act on the state it shares.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `operator()` | `operator()() const` | a call: the function runs by the member's rule, now or later, or the call is folded into one that waits | required | constant, a timer set or moved |
| `pending()` | `pending() const`, exactly `bool` | whether a call waits for its time: a debounce's call, a throttle's trailing one; `false` once the token is stopped | required; [mixin::pacer](../mixin/pacer/README.md) gives it | constant |
| `cancel()` | `cancel() const` | the call that waits dropped; the member stays usable | required; [mixin::pacer](../mixin/pacer/README.md) gives it | constant |

The contract asks for no `noexcept`.

The constructors from a time and a function and `==` of two handles are each class's own, not the family's.

## Implications

`pacer` implies nothing and is implied by nothing.

## Provider

[mixin::pacer\<D\>](../mixin/pacer/README.md) gives `pending()` and `cancel()` over the state of the library's
pacer, the same for both members, compiled once in the library; the call is the class's own. A program's pacer,
whose state is its own, gives the two itself.

## Value

None. Nothing in the library keeps a pacer whose type it does not know.

## The form of a function

- A function over any pacer takes the full class, `const req::declares<async::family::pacer> auto& p`, and calls
  `p()`, `p.pending()` and `p.cancel()`; a task takes it by value, a copy of the handle that shares the state. The
  class's own member or its provider's runs, a static call, and nothing is made at the call.
- A test checks membership with `static_assert(req::declares<T, async::family::pacer>)`, and its negation for a type
  outside the family: a [rate_limiter](../rate_limiter/README.md), a class of the program with the three members and
  no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<async::family::pacer>;`, and the three members, `const`;
every function of the form above takes it then. The provider serves the library's state alone, so a program's class
does not derive it.

## Satisfied by

- [debounce](../debounce/README.md), [throttle](../throttle/README.md), and a class derived from either;
- a class with the line and the three members.

Not by a [rate_limiter](../rate_limiter/README.md), whose callers wait their turn and whose calls are never put off
or folded into one, a [circuit_breaker](../circuit_breaker/README.md), nor by a class with the same members and no
line.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

// Any paced call: a burst of calls, and whether one still waits
void burst(const req::declares<async::family::pacer> auto& paced, int calls) {
    for (int i : range(calls)) {
        paced();
    }
    println("{} calls, one waits: {}", calls, paced.pending());
}

int main() {
    async::debounce save(1s, [] {});
    async::throttle redraw(1s, [] {});
    burst(save, 10);
    burst(redraw, 1);  // the leading call runs at once
    burst(redraw, 5);
    save.cancel();
    println("{} {}", save.pending(), req::declares<async::rate_limiter, async::family::pacer>);
}
```

Output:

```text
10 calls, one waits: true
1 calls, one waits: false
5 calls, one waits: true
false false
```

## See also

- [The families of async](README.md)
- [mixin::pacer](../mixin/pacer/README.md): the provider of `pending` and `cancel`
- [req::declares](../../core/req/declares.md)
