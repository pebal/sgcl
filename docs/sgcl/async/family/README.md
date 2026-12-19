[sgcl](../../README.md) › [async](../README.md) › family

# sgcl::async::family

```cpp
#include <sgcl/async/family.h>   // namespace sgcl::async::family; or <sgcl/async.h>

namespace sgcl::async::family {
    struct completion;         // wait(); co_await x through the member's own awaiter
    struct receiver;           // receive(), try_receive(), on_receive(f), closed()
    struct lockable;           // lock(), try_lock(), unlock()
    struct lock_guard;         // owner(), release()
    struct pacer;              // a call, pending(), cancel()
    struct stoppable_source;   // token(), request_stop(), stop_requested()
    struct task_queue;         // spawn(t)
}
```

The families of async say which classes of the module do one thing with one meaning: what is waited for by itself
until it completes, the streams of values taken from their receiving end, the mutexes and the guards of their locks,
the calls paced on the module's clock, the sides of cancellation that request the stop, and the queues of tasks run
by their own rule. A **family** is a declaration and a contract, never a base class
([the families of core](../../core/family/README.md)): its tag is an empty type in `sgcl::async::family`, and a
class says which families it belongs to in one line in its body:

`using families = sgcl::families<async::family::receiver>;`

Each tag carries its contract, the members the family requires of the full class, and a function that takes any
member asks for the declaration and the contract together, [req::declares](../../core/req/declares.md). Membership
is nominal: a class with the methods and no line is not a member — `std::mutex` among them, which has the three
operations of [lockable](lockable.md) and lists nothing — and one that lists a family without its members is refused
where it is passed, the error saying that the family's contract is not met. No family implies another, and none has a
value: all seven are **static**. A completion is awaited, a lock taken, a value received, a call paced and a task
spawned one at a time, and every member is the library's or the program's own class, which a function takes whole and
calls by name; the class's own method is the one that runs, a static call, and nothing is made at the call.

Two **providers** ([the mixins of async](../mixin/README.md)) are where shared code lives:
[mixin::pacer](../mixin/pacer/README.md), `pending` and `cancel` of the call that waits, the same in a debounce
and a throttle, and [mixin::task_queue](../mixin/task_queue/README.md), `go` of a task and `spawn` and `go` of a
coroutine function over the class's own `spawn` of a task. A class derives one and keeps the line that declares its
family; the provider declares nothing. The other five families have no provider: a task's frame and a promise's
result, a channel's ring and a subscription's cursor, a mutex's channel of one signal and a shared mutex's word of
readers and a writer each follow their member.

## The rules

- **One line declares.** A class lists every family of async it belongs to in its own `using families =
  sgcl::families<…>;`, after its first `public:`, and has the contract's members under the contract's names. The
  line is an alias, not a base: it adds no subobject, changes no size and no layout (a handle stays one word, a task
  two, an executor 32 bytes), and costs nothing at run time.
- **The static form.** A function over any member takes the full class: `req::declares<async::family::x> auto&`
  where it waits, receives, locks, releases, stops or spawns, since those change the object, and
  `const req::declares<async::family::x> auto&` where it only asks (`closed()`, `owner()`, a pacer's call,
  `pending()` and `cancel()`, which are `const`). A task takes a member that is a handle by value, a copy that
  shares the state.
- **The cost is the class's.** A call through the family's form is a static call of the class's own method or of
  its provider's, inline where that one is: nothing is made, kept or looked up at the call.
- **No value.** Nothing in the library keeps a member whose type it does not know: a task, a channel, a mutex or a
  queue is kept by its own type.
- **Where the module takes a member.** The free [spawn](../spawn.md) and [go](../go.md) with a queue take any
  [task_queue](task_queue.md), the program's too; `co_await` [on](../on.md)`(q)` takes the library's two,
  [executor](../executor/README.md) and [strand](../strand/README.md), whose queue it moves the frame onto.
  [condition_variable::wait](../condition_variable/wait.md) takes no family: any lock with `lock()` and `unlock()`,
  as `std::condition_variable_any` does, and [select](../select.md) the cases its members make.
- **A class of the program.** A class joins a family by the line and the contract's members, with or without the
  provider; every function of the form above takes it then as it takes the library's. A type the program cannot
  change joins through one specialization of `sgcl::family_traits<T>` with its `families` line, as
  [lockable](lockable.md) shows for `std::mutex`.
- **A derived class** inherits the line of its base: it is a member where it still meets the contract. A class
  derived from a mutex, a debounce, an executor or a task group is one.
- **Written with `async::`.** The tags stand in `sgcl::async::family` and the providers in `sgcl::async::mixin`,
  beside core's `sgcl::family` and `sgcl::mixin`: under `using namespace sgcl;` they are `async::family::receiver`
  and `async::mixin::pacer`, while a bare `family::` is core's. A file that also writes
  `using namespace sgcl::async;` finds a bare `family::` and `mixin::` ambiguous, and writes them in full.
- **A test** checks membership with `static_assert(req::declares<T, async::family::receiver>)`, and its negation
  for a type outside the family: a class with the methods and no line, a class with the line and a member missing.

## Families

The tags of async, each with its page: the contract as a table, the provider, the members, and the form a function
and a test take.

| Family | Header | Description |
|---|---|---|
| [completion](completion.md) | `family.h` | what is waited for by itself until it completes: `task`, `promise`, `blocking_task`, `event`, `wait_group`, `task_group` |
| [lock_guard](lock_guard.md) | `family.h` | a lock held for a scope: `mutex::guard`, `shared_mutex::guard`, `shared_mutex::shared_guard` |
| [lockable](lockable.md) | `family.h` | the standard's Lockable, declared: `mutex`, `shared_mutex`; `std::mutex` only by a line of the program's |
| [pacer](pacer.md) | `family.h` | a call paced on the module's clock: `debounce`, `throttle`; the provider `mixin::pacer` |
| [receiver](receiver.md) | `family.h` | a stream of values taken from its receiving end: `channel`, `receive_channel`, `broadcast::subscription`, `delay_queue`, `stop_channel` |
| [stoppable_source](stoppable_source.md) | `family.h` | the side of cancellation that requests the stop: `stop_source`, `task_group` |
| [task_queue](task_queue.md) | `family.h` | a queue of tasks run by its own rule: `executor`, `strand`; the provider `mixin::task_queue` |

## What each class declares

| Class | Declares |
|---|---|
| [channel\<T\>](../channel/README.md), `channel<void>`, [receive_channel\<T\>](../receive_channel/README.md), `receive_channel<void>`, [broadcast\<T\>::subscription](../broadcast-subscription/README.md), [delay_queue\<T\>](../delay_queue/README.md), [stop_channel](../stop_channel/README.md) | `receiver` |
| [debounce](../debounce/README.md), [throttle](../throttle/README.md) | `pacer` |
| [executor](../executor/README.md), [strand](../strand/README.md) | `task_queue` |
| [mutex](../mutex/README.md), [shared_mutex](../shared_mutex/README.md) | `lockable` |
| [mutex::guard](../mutex-guard/README.md), [shared_mutex::guard](../shared_mutex-guard/README.md), [shared_mutex::shared_guard](../shared_mutex-shared_guard/README.md) | `lock_guard` |
| [stop_source](../stop_source/README.md) | `stoppable_source` |
| [task\<T\>](../task/README.md), `task<void>`, [promise\<T\>](../promise/README.md), `promise<void>`, [blocking_task\<T\>](../blocking_task/README.md), [event](../event/README.md), [wait_group](../wait_group/README.md) | `completion` |
| [task_group](../task_group/README.md) | `completion`, `stoppable_source` |

The module's errors ([timed_out](../timed_out/README.md), [stopped](../stopped/README.md) and the rest) declare
[sgcl::family::error](../../core/family/error.md), the family of the library's errors. Of no family of async, each
for its reason: the senders (a channel's `send` waits for room and hands a value to one receiver, a
[broadcast](../broadcast/README.md)'s never waits and every subscription gets every value, a
[watch](../watch/README.md)'s replaces its one value), a [watch::receiver](../watch-receiver/README.md), which reads
the latest value rather than taking a stream, a [semaphore](../semaphore/README.md), whose permits come in amounts,
a [rate_limiter](../rate_limiter/README.md), whose callers wait their turn and whose calls are never put off, and
[once](../once/README.md) and [barrier](../barrier/README.md).

## See also

- [req::declares](../../core/req/declares.md): the concept that asks for a family
- [the families of core](../../core/family/README.md): the model, `families` and `family_traits`
- [the mixins of async](../mixin/README.md): the two providers
- [sgcl::async](../README.md)
- `tests/async/families.cpp`: every member, the families both ways, every operation through the family's form
