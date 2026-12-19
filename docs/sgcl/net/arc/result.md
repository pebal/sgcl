[sgcl](../../README.md) › [net](../README.md) › [arc](README.md)

# sgcl::net::arc::result

```cpp
#include <sgcl/net/arc.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::arc {
    struct result {
        arc::status status = arc::status::none;
        size_t oldest_pass = 0;
        string reason;
        vector<hop> chain;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::arc::result` is a chain's verdict (RFC 8617 §5.2): its status, the oldest hop whose message signature
still verifies, why it did not pass, and its hops.

## Member objects

| Member | Description |
|---|---|
| `status` | the chain's [status](status.md) |
| `oldest_pass` | the oldest instance whose message signature verifies (Authentication-Results' `header.oldest-pass`); 0 when every one does, and for a chain that did not pass, whose older signatures are not checked |
| `reason` | why the chain failed; empty for a pass |
| `chain` | the [hops](hop.md), the oldest first, read before anything was verified: there for a chain that failed too |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    auto r = net::arc::verify("From: alice@example.com\r\n\r\nHi\r\n");
    println("{} {}", net::arc::to_string(r.status), r.chain.size());
}
```

Output:

```text
none 0
```

## See also

- [verify](verify.md), [hop](hop.md)
- [arc](README.md)
