[sgcl](../../README.md) › [net](../README.md) › [arc](README.md)

# sgcl::net::arc::status

```cpp
#include <sgcl/net/arc.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::arc {
    enum class status : uint8_t { none, pass, fail };
}
```

A chain's validation status (RFC 8617 §4.4): what a seal's `cv=` says of the chain it sealed, and what an
Authentication-Results field's `arc=` reports; [to_string](to_string.md) writes it so.

| Value | Description |
|---|---|
| `none` | no chain: the message has no set (the first hop's `cv=`) |
| `pass` | every seal and the newest message signature verified |
| `fail` | a set is missing, malformed or does not verify, or a sealer said the chain had failed |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    auto r = net::arc::verify("From: alice@example.com\r\n\r\nHi\r\n");
    println("{}", r.status == net::arc::status::none);
}
```

Output:

```text
true
```

## See also

- [result](result.md), [to_string](to_string.md)
- [arc](README.md)
