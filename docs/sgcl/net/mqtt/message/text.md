[sgcl](../../../README.md) › [net](../../README.md) › [mqtt](../README.md) › [message](README.md)

# sgcl::net::mqtt::message::text

```cpp
string text() const;
```

The payload as text, its bytes as they are: the string that keeps them when they are the whole of one — the
payload of every message received, a message made of a `string` — with no copy; a new string of the bytes otherwise
(a piece, a vector's bytes, a span or a text the constructor copied).

## Parameters

None.

## Return value

The text.

## Complexity

Constant when the payload is a whole string; linear in the payload otherwise.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/mqtt.h>

using namespace sgcl;

int main() {
    string reading = "21.5";
    net::mqtt::message m("sensors/hall", reading);  // text() is the string itself
    vector<byte> raw{byte('2'), byte('2')};
    net::mqtt::message n("sensors/hall", raw);  // text() copies the vector's bytes
    println("{} {}", m.text(), n.text());
}
```

Output:

```text
21.5 22
```

## See also

- [(constructor)](message.md)
- [message](README.md)
