[sgcl](../../README.md) › [net](../README.md) › [tls_rpt](README.md)

# sgcl::net::tls_rpt::send_options

```cpp
#include <sgcl/net/tls_rpt/send.h>   // or <sgcl/net/tls_rpt.h>, <sgcl/net/smtp.h>

namespace sgcl::net::tls_rpt {
    struct send_options {
        net::dns::options dns;
        net::http::client http;
        smtp::options smtp;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::tls_rpt::send_options` is how [send](send.md) delivers a report: where it asks for the domain's record,
how it POSTs to an `https:` destination, how it mails to a `mailto:` one.

## Member objects

| Member | Description |
|---|---|
| `dns` | the resolver of the record ([dns::options](../dns-options.md)) |
| `http` | the [http::client](../http/client/README.md) of the POSTs: TLS roots, proxy, timeouts; its `follow_redirects` is ignored: a redirect is never followed |
| `smtp` | the [smtp::options](../smtp/options.md) of the mail, delivered by MX as [smtp::deliver](../smtp/deliver.md) delivers; its `dkim` must name the sender's [signer](../dkim/signer/README.md), one made of a key: none fails a `mailto:` destination with `EINVAL`, and an empty handle (a default-constructed signer) makes [send](send.md) throw `std::invalid_argument` at the call |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::tls_rpt::send_options o;
    auto ed = net::dkim::algorithm::ed25519_sha256;
    o.smtp.dkim = net::dkim::signer::generate("sender.example", "s1", ed);
    println("{}", o.smtp.dkim->domain());
}
```

Output:

```text
sender.example
```

## See also

- [send](send.md)
- [tls_rpt](README.md)
