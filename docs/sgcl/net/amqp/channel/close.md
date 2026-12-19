[sgcl](../../../README.md) › [net](../../README.md) › [amqp](../README.md) › [channel](README.md)

# sgcl::net::amqp::channel::close, async_close

```cpp
expected<void, io::error> close() const;                       // (1)
async::task<expected<void, io::error>> async_close() const;    // (2)
```

channel.close: the channel ended, its unacknowledged deliveries back to their queues, its consumers ended.

`close` waits on the calling thread; a task awaits `async_close`.

## Parameters

None.

## Return value

Nothing; the error that ended the channel before, `io::errc::closed` for one closed already: a second call sends
nothing.

## Complexity

A round trip.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) `std::system_error`, out of its task, when the wake of a waiting task must start the scheduler's workers and a
  thread cannot be started ([async: The rules](../../../async/README.md#the-rules), 5), as where an
  [executor](../../../async/executor/README.md) runs the task on a thread that is not a worker: it comes after the
  channel's consumers are ended and the method and the publisher confirms waiting on it woken, each woken task queued
  for the workers' next start, and in place of the result.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/amqp.h>

using namespace sgcl;

int main() {
    net::amqp::client c = net::amqp::client::connect("amqp://guest:guest@localhost:5672/").value();
    net::amqp::channel ch = c.open_channel().value();
    println("{}", bool(ch.close()));
    println("{}", bool(ch.declare_queue("after")));
}
```

Output:

```text
true
false
```

## See also

- [open_channel](../client/open_channel.md)
- [channel](README.md)
