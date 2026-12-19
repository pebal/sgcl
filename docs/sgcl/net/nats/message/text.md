[sgcl](../../../README.md) › [net](../../README.md) › [nats](../README.md) › [message](README.md)

# sgcl::net::nats::message::text

```cpp
string text() const;
```

The data as text, its bytes as they are: the string that keeps them when they are the whole of one — the data of
every message received, a message made of a `string` — with no copy; a new string of the bytes otherwise (a piece,
a vector's bytes, a span or a text the constructor copied).

## Parameters

None.

## Return value

The text.

## Complexity

Constant when the data is a whole string; linear in the data otherwise.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/nats.h>

using namespace sgcl;

int main() {
    net::nats::client nc = net::nats::client::connect("nats://localhost:4222").value();
    net::nats::subscription sub = nc.subscribe("greetings").value();
    nc.publish("greetings", "hello").value();
    net::nats::message got = sub.receive().value();  // its data a string of its own
    vector<byte> raw{byte('h'), byte('i')};
    net::nats::message made("greetings", raw);  // text() copies the vector's bytes
    println("{} {}", got.text(), made.text());
}
```

Output:

```text
hello hi
```

## See also

- [(constructor)](message.md)
- [message](README.md)
