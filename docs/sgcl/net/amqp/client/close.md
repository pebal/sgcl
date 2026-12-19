[sgcl](../../../README.md) › [net](../../README.md) › [amqp](../README.md) › [client](README.md)

# sgcl::net::amqp::client::close, async_close

```cpp
expected<void, io::error> close() const;                       // (1)
async::task<expected<void, io::error>> async_close() const;    // (2)
```

connection.close and its close-ok: every channel ended, its unacknowledged deliveries back to their queues, the
connection closed.

`close` waits on the calling thread; a task awaits `async_close`.

## Parameters

None.

## Return value

Nothing; the error that ended the connection before, `io::errc::closed` for one closed already: a second call sends
nothing.

## Complexity

A round trip.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) `std::system_error`, out of its task, when the wake of a waiting task must start the scheduler's workers and a
  thread cannot be started ([async: The rules](../../../async/README.md#the-rules), 5), as where an
  [executor](../../../async/executor/README.md) runs the task on a thread that is not a worker: it comes after every
  channel is ended, the calls waiting on the connection woken and the connection closed, each woken task queued for
  the workers' next start, and in place of the result.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/amqp.h>

using namespace sgcl;

int main() {
    net::amqp::client c = net::amqp::client::connect("amqp://guest:guest@localhost:5672/").value();
    println("{}", bool(c.close()));
    println("{}", bool(c.open_channel()));
}
```

Output:

```text
true
false
```

## See also

- [connect](connect.md)
- [client](README.md)
