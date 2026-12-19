[sgcl](../../README.md) › [net](../README.md) › mta_sts

# sgcl::net::mta_sts

```cpp
#include <sgcl/net/mta_sts.h>   // namespace sgcl::net::mta_sts; or <sgcl/net/smtp.h>
```

SMTP MTA Strict Transport Security (RFC 8461): a mail domain's promise that its exchangers take STARTTLS with a
certificate valid for their names, and which names those are. The domain publishes a TXT [record](record/README.md)
at `_mta-sts.<domain>` and a [policy](policy/README.md) file at `https://mta-sts.<domain>/.well-known/mta-sts.txt`; a
sender that keeps the policy refuses, while it enforces, to deliver in clear text or to a host the policy does not
name, so that an attacker on the path can no longer strip STARTTLS or redirect the MX. Go has no MTA-STS in its
standard library nor in `golang.org/x`; Postfix needs a separate resolver daemon for it.

[smtp::deliver](../smtp/deliver.md) applies every recipient domain's policy by itself, through the process's
[cache](cache/README.md) or one of the program's; [lookup](lookup.md) reads a domain's policy as published now, and
[serve](serve.md) is the publishing side, a handler of the policy file for the program's HTTPS server.
[tls_rpt](../tls_rpt/README.md) reports what a sender saw under the policies.

## The rules

1. A policy is kept until its `max_age` passes and applied from the cache when its record or its fetch fails
   (§5.1); a record whose `id` changed makes the policy fetched again.
2. The fetch is HTTPS with the certificate verified for `mta-sts.<domain>`, status 200, `text/plain`, at most 64 KB,
   no redirect followed (§3.3).
3. Under `enforce` a delivery uses only the exchangers a pattern matches, only over STARTTLS with a certificate
   verified for the exchanger's name; none left is a temporary failure, never a delivery in clear text. Under
   `testing` the mail goes as without a policy and the failures are reported.
4. The records are asked of DNS through the module's own resolver ([dns::options](../dns-options.md)), never of the
   link by multicast DNS: a domain under `.local` has no record, and so no policy.

## Functions

| Function | Header | Description |
|---|---|---|
| [lookup, async_lookup](lookup.md) | `mta_sts.h` | a domain's record and policy as published now, no cache |
| [serve](serve.md) | `mta_sts.h` | an HTTP handler answering the policy file |
| [to_string](to_string.md) | `mta_sts.h` | a mode as a policy writes it |

## Classes

| Class | Header | Description |
|---|---|---|
| [cache](cache/README.md) | `mta_sts.h` | the policies a sender keeps, by domain, until they expire |
| [options](options.md) | `mta_sts.h` | how a policy is looked up: the resolver, the HTTP client, the wait |
| [policy](policy/README.md) | `mta_sts.h` | a policy: the mode, the patterns of the exchangers, the lifetime |
| [record](record/README.md) | `mta_sts.h` | the TXT record at `_mta-sts.<domain>`: the policy's id |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [mode](mode.md) | `mta_sts.h` | `none`, `testing`, `enforce` |

## See also

- [tls_rpt](../tls_rpt/README.md): the reports of TLS sessions under these policies
- [smtp::deliver](../smtp/deliver.md), [smtp::options](../smtp/options.md)
- RFC 8461; `tests/net/mail/mta_sts.cpp`
