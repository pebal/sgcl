[sgcl](../../README.md) › [net](../README.md) › [arc](README.md)

# sgcl::net::arc

```cpp
#include <sgcl/net/arc.h>   // namespace sgcl::net::arc; or <sgcl/net/smtp.h>
```

Authenticated Received Chain (RFC 8617): what each intermediary that forwards a message — a mailing list, a
forwarder, a gateway that rewrites — found of its authentication, sealed so that the next receiver can trust it
though the forwarding broke [SPF](../spf/README.md) (another sending host) and [DKIM](../dkim/README.md) (a changed
subject or footer). Each hop adds a set of three fields: `ARC-Authentication-Results` with what it found,
`ARC-Message-Signature` over the message as it left it (DKIM's signature with an instance number in place of the
identity) and `ARC-Seal` over the sets so far. A receiver that trusts a hop's domain may then take that hop's
results when [DMARC](../dmarc/README.md) fails, which is what keeps mailing lists working under `p=reject`. Go has
no ARC in its standard library nor in `golang.org/x`.

A set is made with a [dkim::signer](../dkim/signer/README.md)'s key, and checked against the keys DKIM publishes at
`<s>._domainkey.<d>`. [seal](seal.md) adds a set, [verify](verify.md) checks a chain and gives its
[result](result.md) with a [hop](hop.md) per set; an [smtp::server](../smtp/server/README.md) whose
[sender_checks](../smtp/sender_checks.md) are set verifies the chain of what it takes.

## The rules

1. A verification never fails: what went wrong is its [status](status.md) `fail` and the reason; a message without
   sets is `none`.
2. The chain is valid when every seal verifies and the newest message signature does; an older hop's message
   signature that no longer verifies only moves `oldest_pass`.
3. A hop seals with the status it verified the incoming chain with; a chain once failed stays failed.
4. The keys are asked of DNS through the module's own resolver ([dns::options](../dns-options.md)), never of the link
   by multicast DNS, each once within one verification and none kept between verifications, all within
   [verify_options](verify_options.md)`::timeout`.

## Functions

| Function | Header | Description |
|---|---|---|
| [seal](seal.md) | `arc.h` | the message with a new ARC set put first |
| [to_string](to_string.md) | `arc.h` | a status as `cv=` and Authentication-Results write it |
| [verify, async_verify](verify.md) | `arc.h` | a message's chain checked |

## Classes

| Class | Header | Description |
|---|---|---|
| [hop](hop.md) | `arc.h` | one set of a chain: the sealer's domain, its `cv=`, its results |
| [result](result.md) | `arc.h` | a chain's verdict: the status, the oldest hop that still verifies, the hops |
| [seal_options](seal_options.md) | `arc.h` | how a set is made: the canonicalizations, the fields signed, the time |
| [verify_options](verify_options.md) | `arc.h` | how a chain is verified: the resolver, the time |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [status](status.md) | `arc.h` | `none`, `pass`, `fail` |

## See also

- [dkim](../dkim/README.md), [dmarc](../dmarc/README.md)
- [smtp::check_sender](../smtp/check_sender.md), [smtp::authentication_results](../smtp/authentication_results/README.md)
- RFC 8617; `tests/net/mail/arc.cpp`
