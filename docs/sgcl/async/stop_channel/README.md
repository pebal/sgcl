[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::stop_channel

```cpp
#include <sgcl/async/stop_token.h>   // or <sgcl/async.h>

namespace sgcl::async {
    class stop_channel {
    public:
        using families = sgcl::families<family::receiver>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

The channel a stop closes, from its receiving end: what [stop_token::channel](../stop_token/channel.md) gives. It
has the operations of a [receive_channel](../receive_channel/README.md)`<void>`, a receive, its case of a select and
the looks, with no send and no close, and its waits are those of the stop: while a receive or a case of it waits,
the source of the stop is held by its parent, as [stopped](../stop_token/stopped.md) and
[on_stop](../stop_token/on_stop.md) hold it, so that the stop of any source above reaches the wait. A Go program
gets `ctx.Done()`, a `<-chan struct{}`; here the channel is a type of its own because its waits do more than a
channel's.

A function that takes a [receive_channel](../receive_channel/README.md)`<void>` is given one by an explicit
conversion, `static_cast<async::receive_channel<void>>(stop)`: the conversion is spelled out because waits through
the generic handle hold nothing ([operator receive_channel](operator_conv.md)).

## Rules

- A `stop_channel` is a handle: one word, the tracked word of the stop's state, which it keeps alive; `==` says
  whether two are the same stop's. It is made by [stop_token::channel](../stop_token/channel.md), or copied from
  another; there is no empty one.
- [receive](receive.md) returns an [operation](../operation/README.md), carried out by `co_await` in a task or by
  `.wait()` on a thread ([README: Waiting operations](../README.md#waiting-operations)); it ends, `false`, when the
  stop is requested. Nothing is ever sent on the channel.
- A wait on it in a task, a receive or a case of a [select](../select.md), holds the source in its parent from
  before it registers until it ends: woken, its case lost, or its task destroyed. A thread's `receive().wait()`
  holds nothing: the thread's stack keeps the state, which the parent reaches.
- In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a source that dies in
  the same sweep, the handle is a channel closed for good: every operation answers as after the stop, nothing of
  the state is read ([the rules of core](../../core/README.md#the-rules), rule 5).

## How it works

The handle names the stop's state, not its channel: a wait counts itself on the state before it registers on the
channel and counts itself off when it ends; the first wait makes the source's entry on its parent's list strong,
up the chain of sources, and the last one makes it weak again ([stop_source](../stop_source/README.md)). A task
waiting on the channel is held by the channel alone, and the state by its parent: with a weak entry the collector
would take both, and the parent's stop would find nobody. A wait costs two atomic counts on the state, and the
first and the last of a run of waits a store into the entry each, and the last one more look at the count;
nothing is allocated for it. A source without a parent, or one stopped already, holds nothing. The looks ([closed](closed.md),
[try_receive](try_receive.md)) are the channel's own.

## Member types

| Type | Definition |
|---|---|
| `value_type` | `void` |
| `size_type` | `size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](stop_channel.md) | makes another handle of the same stop's channel |
| `(destructor)` | lets go of the handle; the state is the collector's once nothing holds it |
| [operator=](operator_assign.md) | makes the handle one of another stop's channel |
| [operator receive_channel](operator_conv.md) | the generic receiving end of the same channel, explicitly: its waits hold nothing |

#### Operations

| Function | Description |
|---|---|
| [receive](receive.md) | waits for the stop, holding the source |
| [try_receive](try_receive.md) | receives a signal if one is there: never, on a stop's channel |

#### Select cases

| Function | Description |
|---|---|
| [on_receive](on_receive.md) | a case of a select served by the stop, holding the source while it waits |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether no signal is there: always |
| [size](size.md) | the number of signals in the buffer: 0 |
| [capacity](capacity.md) | the size of the buffer: 0 |

#### Observers

| Function | Description |
|---|---|
| [closed](closed.md) | checks whether the stop has been requested |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are of the same stop's channel |

## Complexity

Constant: a look reads the channel's flag; a receive that does not wait is the channel's, one that waits allocates
its waiter, one managed object, and counts itself on the state; the source's entry on its parent's list, made with
the source, is written, never added to: a wait adds no node to the parent's list. Copying a `stop_channel` copies
one tracked word.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> worker(async::stop_channel stop, async::channel<int> jobs) {
    for (;;) {
        bool stopped = false;
        co_await async::select(jobs.on_receive([](int n) { println("job {}", n); }),
                               stop.on_receive([&] { stopped = true; }));
        if (stopped) {
            println("stopped");
            co_return;
        }
    }
}

int main() {
    async::stop_source server;
    async::stop_source request(server.token());  // a child: stopped with the server
    async::channel<int> jobs;
    async::task<> working = async::spawn(worker(request.token().channel(), jobs));
    jobs.send(1).wait();
    server.request_stop();
    working.wait();
}
```

Output:

```text
job 1
stopped
```

## See also

- [stop_token::channel](../stop_token/channel.md): where it comes from
- [receive_channel](../receive_channel/README.md): the generic receiving end it converts to
- [select](../select.md): a wait on several channels at once
- [README: Handles](../README.md#handles), [README: Waiting operations](../README.md#waiting-operations)
- [family::receiver](../family/receiver.md): the family it declares
