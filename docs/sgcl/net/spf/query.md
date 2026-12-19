[sgcl](../../README.md) › [net](../README.md) › [spf](README.md) › query

# sgcl::net::spf::query

```cpp
#include <sgcl/net/spf.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::spf {
    struct query {
        ip_address client;
        string sender;
        string helo;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::spf::query` is what [check](check.md) is asked, by name: `check({.client = …, .sender = …, .helo = …})`.
A plain struct, its fields in the order of the positional `check(client, sender, helo)`. The sender and the HELO
name are both names of mail hosts and read alike without their names; swapped, the check is made for another domain
and no error says so, which the names at the call rule out.

## Member objects

| Member | Description |
|---|---|
| `client` | the address of the host that sends: the SMTP client's; an empty address is `none`, "no client address" |
| `sender` | MAIL FROM's address, `"user@example.com"`; empty by default: the null sender, checked as `postmaster@` the HELO name |
| `helo` | the HELO or EHLO name, for the null sender and for `%{h}`; empty by default |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::spf::query bounce;
    bounce.client = net::ip_address("192.0.2.25");
    bounce.helo = "mail.example.com";
    net::spf::result r = net::spf::check(bounce);
    println("{} for {}", net::spf::to_string(r.status), r.domain);
}
```

Sample output:

```text
none for mail.example.com
```

## See also

- [check](check.md): what takes it
- [options](options.md)
- [spf](README.md)
