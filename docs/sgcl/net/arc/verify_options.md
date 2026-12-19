[sgcl](../../README.md) › [net](../README.md) › [arc](README.md)

# sgcl::net::arc::verify_options

```cpp
#include <sgcl/net/arc.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::arc {
    struct verify_options {
        net::dns::options dns;
        optional<time::datetime> at;
        duration timeout = 20 * second;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::arc::verify_options` is how [verify](verify.md) checks a chain: where it asks for the keys, the time an
expiration (`x=`) of a message signature is compared against, and how long the whole verification may take. A chain
is up to 50 sets, each naming the keys of its seal and of its message signature: without the bound, a name server that
never answers would hold one verification for the resolver's timeout a hundred times over.

## Member objects

| Member | Description |
|---|---|
| `dns` | the resolver of the keys ([dns::options](../dns-options.md)): its servers empty, `/etc/resolv.conf`'s |
| `at` | the time `x=` is compared against; none by default: now |
| `timeout` | the time the verification may take, its key lookups together: a lookup past it is not made, one in progress ends with it. A seal whose key did not come in time, or the newest message signature not verified by then, fails the chain ("the verification took longer than its timeout", after `seal N: ` for a seal); an older message signature not verified by then only moves `oldest_pass`. 20 seconds by default, zero for no bound |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::arc::verify_options o;
    println("{} {}", o.dns.servers.size(), o.timeout);
}
```

Output:

```text
0 20s
```

## See also

- [verify](verify.md)
- [arc](README.md)
