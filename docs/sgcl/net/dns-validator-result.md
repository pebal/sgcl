[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › [validator](dns-validator/README.md) › result

# sgcl::net::dns::validator::result

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        class validator {
        public:
            struct result {
                dns::security security = dns::security::bogus;
                string reason;
                uint16_t ede = 0;
                uint32_t ttl_cap = 0;
            };
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::validator::result` is the verdict of one [validate](dns-validator/validate.md): the
[security](dns-security.md), and for what is not secure the reason in words and the Extended DNS Error (RFC 8914) a
server answers it with.

## Member objects

| Member | Description |
|---|---|
| `security` | the verdict ([security](dns-security.md)); `bogus` by default |
| `reason` | insecure, bogus, indeterminate: why, `"the RRSIG of www.example.test. A does not verify"`, `"RRSIG of example.com. A expired 2026-10-01T00:00:00Z"`; empty for secure |
| `ede` | bogus and indeterminate: RFC 8914's code — 6 DNSSEC Bogus, 7 Signature Expired, 8 Signature Not Yet Valid, 9 DNSKEY Missing, 10 RRSIGs Missing, 11 No Zone Key Bit Set, 12 NSEC Missing, 1 Unsupported DNSKEY Algorithm, 2 Unsupported DS Digest Type, 23 Network Error; 0 none |
| `ttl_cap` | secure: the most the records may be kept for, the least of the RRSIGs' original TTLs and the time to their expiry (RFC 4035 §5.3.3); 0 none |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::validator v;
    net::dns::validator::result r = v.validate(vector<byte>(3));
    println("{} [{}] {}", r.security == net::dns::security::bogus, r.reason, r.ede);
}
```

Output:

```text
true [a message that does not read: a message shorter than its header] 6
```

## See also

- [validate, async_validate](dns-validator/validate.md)
- [security](dns-security.md)
