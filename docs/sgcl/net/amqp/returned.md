[sgcl](../../README.md) › [net](../README.md) › [amqp](README.md)

# sgcl::net::amqp::returned

```cpp
#include <sgcl/net/amqp/types.h>   // or <sgcl/net/amqp.h>

namespace sgcl::net::amqp {
    struct returned {
        slice<const byte> body;
        amqp::properties properties;
        int reply_code = 0;
        string reply_text;
        string exchange;
        string routing_key;

        string text() const;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::amqp::returned` is a publication the broker gave back (basic.return): a mandatory one no queue took.
Its body is bytes, a [slice](../../core/slice/README.md) that holds the object they lie in, as received a string of
its own, as a [delivery](delivery.md)'s. A copy shares the body.

## Member objects

| Member | Description |
|---|---|
| `body` | the message's bytes, a `slice<const byte>` with the string they lie in |
| `properties` | its [properties](properties.md) |
| `reply_code` | why: 312 no route |
| `reply_text` | the broker's text: "NO_ROUTE" |
| `exchange` | the exchange it was published to |
| `routing_key` | its routing key |

## Member functions

| Function | Description |
|---|---|
| `text` | `string text() const;` the body as text: the string it lies in, no copy, when the body is the whole of one, as a body returned is; a copy of the bytes otherwise |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/amqp.h>

using namespace sgcl;

int main() {
    net::amqp::client c = net::amqp::client::connect("amqp://guest:guest@localhost:5672/").value();
    net::amqp::channel ch = c.open_channel().value();
    ch.publish("", "missing-queue", "x", {}, {.mandatory = true}).value();
    println("{}", ch.receive_returned()->routing_key);
}
```

Output:

```text
missing-queue
```

## See also

- [receive_returned](channel/receive_returned.md)
