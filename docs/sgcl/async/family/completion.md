[sgcl](../../README.md) › [async](../README.md) › [family](README.md)

# sgcl::async::family::completion

```cpp
#include <sgcl/async/family.h>   // or <sgcl/async.h>

namespace sgcl::async::family {
    struct completion;  // wait(); co_await x through the member's own awaiter
}
```

The family of what the module waits for by itself until it completes: whatever a thread blocks on with `wait()` and
a task suspends on with `co_await x`, and declares the family in one line. Its members are
[task\<T\>](../task/README.md) and `task<void>`, [promise\<T\>](../promise/README.md) and `promise<void>`,
[blocking_task\<T\>](../blocking_task/README.md), [event](../event/README.md), [wait_group](../wait_group/README.md)
and [task_group](../task_group/README.md). What the wait gives, a result or nothing, and what completes each — a
task's frame at its end, a promise's value set, a job of the blocking pool done, an event set, a count of work back
at zero, every child of a scope finished — are the member's. The family is static: a function over it takes the full
class and calls its operations through its own type.

## Contract

What a function over `req::declares<async::family::completion> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `wait()` | `wait()`, on an object it may change | blocks the calling thread until the member completes, and gives what the member gives: a task's result, nothing for an event | required | the member's: a wait on its channel or its frame |
| `co_await x` | the member's own awaiter | suspends a task until then, the worker given back meanwhile | every member of the library has it; the contract does not ask it | as `wait()` |

The contract asks for no `noexcept`; every member's `wait()` is `noexcept` but where it rethrows what the work threw
(a task, a promise, a blocking task, a task group).

A select's case (`on_done`, `on_set`), `is_set`, `add` and `done` of a wait group, a task's `result` and a promise's
`set` are each class's own, not the family's: `wait_group::done()` counts work off rather than asking whether it is
done.

## Implications

`completion` implies nothing and is implied by nothing.

## Provider

None. The body of each wait follows its member.

## Value

None. Nothing in the library keeps a completion whose type it does not know.

## The form of a function

- A function over any completion takes the full class, `req::declares<async::family::completion> auto& c`, and
  calls `c.wait()` on a thread; a task takes a member that is a handle (an event, a wait group, a promise) by value,
  `req::declares<async::family::completion> auto c`, a copy that shares the state, and writes `co_await c`. A task
  or a blocking task, which are moved and not copied, is taken by reference or moved in. The class's own member
  runs, a static call, and nothing is made at the call.
- A test checks membership with `static_assert(req::declares<T, async::family::completion>)`, and its negation for
  a type outside the family: a [channel](../channel/README.md), a class of the program with `wait()` and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<async::family::completion>;`, and a `wait()`; every
function of the form above that calls `wait()` takes it then, and one that writes `co_await c` asks the class for an
awaiter too.

## Satisfied by

- [task\<T\>](../task/README.md), `task<void>`, [promise\<T\>](../promise/README.md), `promise<void>`,
  [blocking_task\<T\>](../blocking_task/README.md), [event](../event/README.md), [wait_group](../wait_group/README.md),
  [task_group](../task_group/README.md);
- a class with the line and `wait()`.

Not by a [channel](../channel/README.md), whose end is a close, a [semaphore](../semaphore/README.md), a
[once](../once/README.md) or a [barrier](../barrier/README.md); nor by a class with the same members and no line.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any completion that is a handle, waited for in a task
async::task<> after(req::declares<async::family::completion> auto done, string what) {
    co_await done;
    println("{} done", what);
}

int main() {
    async::event ready;
    async::wait_group work;
    work.add(2);
    auto a = async::spawn(after(ready, "event"));
    ready.set();
    a.wait();
    auto b = async::spawn(after(work, "wait group"));
    work.done();
    work.done();
    b.wait();
    println("{} {}", req::declares<async::promise<int>, async::family::completion>,
            req::declares<async::semaphore, async::family::completion>);
}
```

Output:

```text
event done
wait group done
true false
```

## See also

- [The families of async](README.md)
- [README: Waiting operations](../README.md#waiting-operations): the two ways a wait is carried out
- [select](../select.md): the completions' cases
- [req::declares](../../core/req/declares.md)
