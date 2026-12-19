[sgcl](../../README.md) › [async](../README.md) › [stop_channel](README.md)

# sgcl::async::stop_channel::receive

```cpp
auto receive() const noexcept;
```

Waits for the stop: a receive on the stop's channel, which nothing ever sends on, so the wait ends when the stop is
requested, and at once when it has been. The call makes an [operation](../operation/README.md) that does nothing
yet; a task writes `co_await stop.receive()`, suspended with no thread held, and a thread writes
`stop.receive().wait()` and blocks. [stop_token::stopped](../stop_token/stopped.md) is the same wait with nothing
given back.

## How it works

In a task, the wait counts itself on the stop's state before it registers on the channel, so that the source is
held by its parent, and its parent by its own, while the wait is on ([stop_source](../stop_source/README.md)): a task
held by nothing but the channel is woken by the stop of any source above. The count is taken back when the wait
ends, or right away when it did not have to wait. A thread's wait counts nothing: its stack keeps the state. Costs:
the channel's receive (one waiter, one managed object, for a wait that suspends), two atomic counts on the state,
and a store into the source's entry on its parent's list when the wait is the only one; no node of the list.

## Parameters

None.

## Return value

An [operation](../operation/README.md) that gives, both by `co_await` in a task and by `.wait()` on a thread,
`false` once the stop has been requested: a stop's channel carries no signal.

## Complexity

Constant when the stop has been requested; otherwise the channel's receive, which waits.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> watch(async::stop_channel stop) {
    co_await stop.receive();
    println("stopped");
}

int main() {
    async::stop_source source;
    async::task<> watching = async::spawn(watch(source.token().channel()));
    source.request_stop();
    watching.wait();
}
```

Output:

```text
stopped
```

## See also

- [on_receive](on_receive.md): the same wait as a case of a select
- [stop_token::stopped](../stop_token/stopped.md): the wait for the stop, with nothing given back
- [sgcl::async::stop_channel](README.md)
