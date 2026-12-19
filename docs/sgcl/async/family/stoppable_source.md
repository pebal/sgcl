[sgcl](../../README.md) › [async](../README.md) › [family](README.md)

# sgcl::async::family::stoppable_source

```cpp
#include <sgcl/async/family.h>   // or <sgcl/async.h>

namespace sgcl::async::family {
    struct stoppable_source;  // token() -> stop_token, request_stop(), stop_requested() -> bool
}
```

The family of the sides of cancellation that request the stop, C++26's `stoppable_source`, declared: whatever gives
the [stop_token](../stop_token/README.md) its tasks look at, requests the stop and says whether it was requested,
and declares the family in one line. Its members are [stop_source](../stop_source/README.md) and
[task_group](../task_group/README.md), whose token its children are given and which stops them on the first
exception. What else ends in a stop — a parent's token, a timer, a group's failure — is the member's. The family is
static: a function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `req::declares<async::family::stoppable_source> auto&` may call, on an object it may change.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `token()` | `token()`, exactly [stop_token](../stop_token/README.md) | the token the tasks look at, sharing the source's state | required | constant |
| `request_stop()` | `request_stop()` | requests the stop: every token sees it, every callback and waiting task is woken; a second request does nothing | required | the callbacks and wakes registered |
| `stop_requested()` | `stop_requested()`, exactly `bool` | whether the stop was requested | required | constant |

The contract asks for no `noexcept`; `token()` and `stop_requested()` are `const` and `noexcept` in both members.

The timed stop of a stop source, a task group's `spawn`, `wait` and limit are each class's own, not the family's.

## Implications

`stoppable_source` implies nothing and is implied by nothing; a task group is also a [completion](completion.md), by
a line of its own that lists both.

## Provider

None. A task group's three calls forward to the stop source it holds.

## Value

None. Nothing in the library keeps a source whose type it does not know; what goes to a task is its token.

## The form of a function

- A function over any source takes the full class, `req::declares<async::family::stoppable_source> auto& s`, and
  calls `s.request_stop()`; the class's own member runs, a static call, and nothing is made at the call. Both members
  are handles: a copy shares the stop.
- A test checks membership with `static_assert(req::declares<T, async::family::stoppable_source>)`, and its negation
  for a type outside the family: a [stop_token](../stop_token/README.md), a class of the program with the three
  members and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<async::family::stoppable_source>;`, and the three
members; every function of the form above takes it then.

## Satisfied by

- [stop_source](../stop_source/README.md), [task_group](../task_group/README.md), and a class derived from either;
- a class with the line and the three members.

Not by a [stop_token](../stop_token/README.md), the side that sees the stop, a
[supervisor](../supervisor/README.md), nor by a class with the same members and no line.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any source: its token, before and after the stop
void stop(req::declares<async::family::stoppable_source> auto& source) {
    async::stop_token token = source.token();
    print("{} ", token.stop_requested());
    source.request_stop();
    println("{} {}", token.stop_requested(), source.stop_requested());
}

int main() {
    async::stop_source shutdown;
    stop(shutdown);
    async::task_group scope;
    stop(scope);
    scope.wait();
    println("{}", req::declares<async::stop_token, async::family::stoppable_source>);
}
```

Output:

```text
false true true
false true true
false
```

## See also

- [The families of async](README.md)
- [stop_token](../stop_token/README.md): what the tasks look at
- [completion](completion.md): the task group's other family
- [req::declares](../../core/req/declares.md)
