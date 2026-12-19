[sgcl](../../../README.md) › [net](../../README.md) › [amqp](../README.md) › [channel](README.md)

# sgcl::net::amqp::channel::get, async_get

```cpp
expected<optional<delivery>, io::error> get(const string& queue, bool no_ack = false) const;    // (1)
async::task<expected<optional<delivery>, io::error>> async_get(string queue,                    // (2)
                                                               bool no_ack = false) const;
```

basic.get: the queue's next message, or none when it is empty. A round trip a message: a consumer is the way to
read many.

`get` waits on the calling thread; a task awaits `async_get`.

## Parameters

| Parameter | Description |
|---|---|
| `queue` | the queue |
| `no_ack` | acknowledged by the broker as it sends: no [ack](ack.md) needed |


## Return value

The [delivery](../delivery.md) (its `message_count` the messages left), or none; `errc::not_found`;
`errc::syntax_error` for a name past 255 bytes, refused before anything is sent; `errc::content_too_large` for a
message whose body is past the client's [max_body](../client-options.md), which ends the connection before a byte of
the body is read.

## Complexity

- (1–2) A round trip. A body frame that has not all come with the read of its head is read straight into the
  delivery's string: its rest in as many reads as the socket needs, then one more for the frame's end octet (three
  reads in all for a body of 64 KiB over loopback).
- (2) At most nine managed allocations for a message with a routing key, no exchange name and no properties, and a
  body of up to 64 KiB, the key and the body among them. Each further string of the delivery adds its own; a larger
  body adds the rooms it is read into, under twice its size in all.
- (1) Those of (2), and what its wait on the calling thread takes.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/amqp.h>

using namespace sgcl;

int main() {
    net::amqp::client c = net::amqp::client::connect("amqp://guest:guest@localhost:5672/").value();
    net::amqp::channel ch = c.open_channel().value();
    ch.declare_queue("inbox").value();
    ch.publish("", "inbox", "first").value();
    ch.publish("", "inbox", "second").value();
    auto d = ch.get("inbox").value();
    println("{} {}", d->text(), d->message_count);
    ch.ack(d->delivery_tag);
}
```

Output:

```text
first 1
```

## See also

- [consume](consume.md)
- [delivery](../delivery.md)
- [channel](README.md)
