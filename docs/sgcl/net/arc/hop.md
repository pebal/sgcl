[sgcl](../../README.md) › [net](../README.md) › [arc](README.md)

# sgcl::net::arc::hop

```cpp
#include <sgcl/net/arc.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::arc {
    struct hop {
        size_t instance = 0;
        string domain;
        string selector;
        string algorithm;
        arc::status seal = arc::status::none;
        bool signature_valid = false;
        optional<smtp::authentication_results> results;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::arc::hop` is one set of a chain as [verify](verify.md) read it: who sealed it, what it said of the chain
before it, whether its message signature still verifies, and the results it recorded — what a receiver's local
policy reads to decide whether it trusts a forwarder's SPF and DKIM when its own failed.

## Member objects

| Member | Description |
|---|---|
| `instance` | `i=`: 1 for the first hop |
| `domain`, `selector` | the seal's `d=` and `s=` |
| `algorithm` | the seal's `a=` (`"rsa-sha256"`, `"ed25519-sha256"`) |
| `seal` | the `cv=` the sealer wrote |
| `signature_valid` | its `ARC-Message-Signature` verified (the newest once the sets are well formed and their `cv=` values in order, the older ones only for a valid chain, down to the first that fails) |
| `results` | its `ARC-Authentication-Results` as an [authentication_results](../smtp/authentication_results/README.md); none when they do not parse |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    auto key = crypto::ed25519::private_key::from_seed(crypto::sha256::of("the list's key"));
    net::dkim::signer s("lists.example.org", "arc1", key->to_pem().as_span());
    net::smtp::authentication_results ar("lists.example.org; spf=pass smtp.mailfrom=example.com");
    string m = "From: alice@example.com\r\nTo: list@lists.example.org\r\n"
               "Subject: Hi\r\n\r\nHello.\r\n";
    auto sealed = net::arc::seal(m, s, ar, net::arc::status::none);
    auto h = net::arc::verify(*sealed).chain[0];
    string cv = net::arc::to_string(h.seal);
    println("{} {} {} {} {}", h.instance, h.domain, h.selector, h.algorithm, cv);
    println("{}", h.results->results[0].method);
}
```

Output:

```text
1 lists.example.org arc1 ed25519-sha256 none
spf
```

## See also

- [result](result.md)
- [arc](README.md)
