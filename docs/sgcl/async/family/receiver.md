[sgcl](../../README.md) › [async](../README.md) › [family](README.md)

# sgcl::async::family::receiver

```cpp
#include <sgcl/async/family.h>   // or <sgcl/async.h>

namespace sgcl::async::family {
    struct receiver;  // receive(), try_receive(), on_receive(f), closed() const -> bool
}
```

The family of the streams of values taken from their receiving end: whatever gives the next value of a stream to one
who waits for it, nothing once the stream is closed and drained, and declares the family in one line. Its members
are [channel\<T\>](../channel/README.md) and `channel<void>`, [receive_channel\<T\>](../receive_channel/README.md)
and `receive_channel<void>`, [broadcast\<T\>::subscription](../broadcast-subscription/README.md),
[delay_queue\<T\>](../delay_queue/README.md) and [stop_channel](../stop_channel/README.md). It is Go's `<-ch`, asked
for statically. What the value is, an `optional<T>` or a `bool` of a signal, and where it comes from — a channel's
ring, a subscription's cursor into the broadcast's ring, a delay queue's heap of times, a stop — are the member's.
The family is static: a function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `req::declares<async::family::receiver> auto&` may call: `receive`, `try_receive` and
`on_receive` on an object it may change, `closed` on a `const` one.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `receive()` | `receive()`, an [operation](../operation/README.md) | waits for the next value: `co_await r.receive()` in a task, `r.receive().wait()` on a thread; an empty `optional` (`false` for a stream of signals) once the stream is closed and drained | required | constant when a value is there; a wait otherwise |
| `try_receive()` | `try_receive()` | the next value if one is there now, never waiting for one to come: an `optional<T>`, a `bool` for a stream of signals | required | constant |
| `on_receive(f)` | `on_receive(F)` | a case of a [select](../select.md): `f` called with the value, or for a stream of signals with none, when this case is the one taken | required | constant |
| `closed()` | `closed() const`, exactly `bool` | whether the stream is closed (values may still be there to drain) | required | constant |

The contract asks for no `noexcept`.

`send` of a channel, `lagged` of a subscription, `insert` of a delay queue, `close`, `capacity` and `size` are each
class's own, not the family's.

## Implications

`receiver` implies nothing and is implied by nothing.

## Provider

None. Each operation is the member's own call into its state.

## Value

None. Nothing in the library keeps a receiver whose type it does not know.

## The form of a function

- A function over any receiver takes the full class, `req::declares<async::family::receiver> auto& r`, and calls
  `r.try_receive()`; a task takes it by value, `req::declares<async::family::receiver> auto r`, a copy of the handle
  that shares the stream (a subscription, which is no handle, is moved in), and writes `co_await r.receive()`. The
  class's own member runs, a static call, and nothing is made at the call. A subscription's `try_receive` moves its
  cursor, so even a look takes a reference that is not `const`.
- A test checks membership with `static_assert(req::declares<T, async::family::receiver>)`, and its negation for a
  type outside the family: a [stop_token](../stop_token/README.md), a class of the program with the four members and
  no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<async::family::receiver>;`, and the four members of the
contract's shape; every function of the form above takes it then. A [select](../select.md) takes the cases its
`on_receive` makes only when they are cases of the module.

## Satisfied by

- [channel\<T\>](../channel/README.md), `channel<void>`, [receive_channel\<T\>](../receive_channel/README.md),
  `receive_channel<void>`, [broadcast\<T\>::subscription](../broadcast-subscription/README.md),
  [delay_queue\<T\>](../delay_queue/README.md), [stop_channel](../stop_channel/README.md);
- a class with the line and the four members.

Not by a [watch](../watch/README.md)'s [receiver](../watch-receiver/README.md), which reads the latest value rather
than taking a stream, a [stop_token](../stop_token/README.md), whose [channel](../stop_token/channel.md) is the
receiver, an [event](../event/README.md), a [broadcast](../broadcast/README.md) itself (its subscriptions are);
nor by a class with the same members and no line.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any receiver that is a handle, in a task: every value until the stream is closed
async::task<int> count(req::declares<async::family::receiver> auto from) {
    int n = 0;
    while (co_await from.receive()) {
        ++n;
    }
    co_return n;
}

int main() {
    async::channel<int> lines(8);
    for (int i : {0, 1, 2}) {
        lines.try_send(i);
    }
    lines.close();
    async::stop_source stop;
    async::stop_channel stopped = stop.token().channel();
    auto counted = async::spawn(count(lines));
    stop.request_stop();
    println("{}", counted.wait());
    println("{}", count(stopped).wait());
    println("{} {}", req::declares<async::delay_queue<int>, async::family::receiver>,
            req::declares<async::stop_token, async::family::receiver>);
}
```

Output:

```text
3
0
true false
```

## See also

- [The families of async](README.md)
- [select](../select.md): their `on_receive` as a case
- [completion](completion.md): what is waited for until it completes
- [req::declares](../../core/req/declares.md)
