[sgcl](../../README.md) › [net](../README.md) › [amqp](README.md)

# sgcl::net::amqp::delivery

```cpp
#include <sgcl/net/amqp/types.h>   // or <sgcl/net/amqp.h>

namespace sgcl::net::amqp {
    struct delivery {
        slice<const byte> body;
        amqp::properties properties;
        string consumer_tag;
        uint64_t delivery_tag = 0;
        bool redelivered = false;
        string exchange;
        string routing_key;
        uint32_t message_count = 0;

        string text() const;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::amqp::delivery` is a message as a [consumer](consumer/README.md) receives it, or [get](channel/get.md).
Its body is bytes, a [slice](../../core/slice/README.md) that holds the object they lie in, as received a string of
its own the client made as the frames came: kept, or sent to another thread, as it is, and passed on to
[publish](channel/publish.md) with no copy. A copy of a delivery shares the body.

## Member objects

| Member | Description |
|---|---|
| `body` | the message's bytes, a `slice<const byte>` with the string they lie in |
| `properties` | its [properties](properties.md) |
| `consumer_tag` | the consumer's tag; empty for get |
| `delivery_tag` | what [ack](channel/ack.md), nack and reject take, on this channel |
| `redelivered` | delivered before and not acknowledged |
| `exchange` | the exchange it was published to |
| `routing_key` | its routing key |
| `message_count` | get: the messages left in the queue |

## Member functions

| Function | Description |
|---|---|
| `text` | `string text() const;` the body as text: the string it lies in, no copy, when the body is the whole of one, as a delivery received is; a copy of the bytes otherwise |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/amqp.h>

using namespace sgcl;

int main() {
    net::amqp::client c = net::amqp::client::connect("amqp://guest:guest@localhost:5672/").value();
    net::amqp::channel ch = c.open_channel().value();
    ch.declare_queue("d").value();
    ch.publish("", "d", "payload").value();
    auto d = ch.get("d").value();
    println("[{}] {} {}", d->exchange, d->routing_key, d->text());
    ch.ack(d->delivery_tag);
}
```

Output:

```text
[] d payload
```

## See also

- [consumer](consumer/README.md)
- [get](channel/get.md)
