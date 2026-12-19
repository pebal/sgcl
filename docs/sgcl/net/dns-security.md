[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › security

# sgcl::net::dns::security

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        enum class security : uint8_t {
            unchecked,
            secure,
            insecure,
            bogus,
            indeterminate
        };
    };
}
```

What DNSSEC validation says of an answer (RFC 4033 §5, RFC 4035 §4.3): the `security` of an
[answer](dns-answer.md) that [ask](dns/ask.md) gave with `options::dnssec`, and of a
[validator::result](dns-validator-result.md).

| Value | Description |
|---|---|
| `unchecked` | not validated: `options::dnssec` false, or an answer that was not asked to be |
| `secure` | a chain of signatures from a trust anchor to the records, or to the proof that none exist |
| `insecure` | proved outside every signed zone: a delegation without DS proved by NSEC or NSEC3, an NSEC3 opt-out span, only unsupported algorithms (RSA/SHA-1, RFC 8624), NSEC3 iterations past 50 (RFC 9276), a negative trust anchor (RFC 7646), a resolver that passes no DNSSEC records, multicast DNS |
| `bogus` | should have been secure and is not: a signature that does not verify, has expired or is missing, a proof that does not hold, a record outside the question's chain |
| `indeterminate` | the chain could not be fetched: an upstream timed out or failed |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    ns.put_zone(net::dns::zone::parse(R"(
$ORIGIN example.test.
$TTL 300
@      SOA    ns1 hostmaster 1 3600 600 86400 300
       NS     ns1
       DNSKEY 257 3 15 L7zfwbU4KsKHIQBjFMkRuyUuRx38esRnfVbwAttnJfk=
       RRSIG  DNSKEY 15 2 300 20600101000000 20260101000000 15738 example.test. (
              6ld4Ljh1YCklW+J4O0HHl9X3dzIn00dwMQYpV/kOzI9U+r/MJH2FCGQU
              bJwzW/kol21DU+rqoG4rJPk+/xpLBQ== )
ns1    A      127.0.0.1
www    A      192.0.2.10
       RRSIG  A 15 3 300 20600101000000 20260101000000 15738 example.test. (
              ToC3VOo+WnK7wUVk23lGPZo9y79JxBM9IVedht6C/aUUF3vLswuuwzF8
              THDirdXT6riYMQ3145CqlLlAD9UcAQ== )
_443._tcp.www TLSA 3 1 1 (
              ed422cda6171562c6556732af6ee3dab87a1c2a5cbd682b60fea872b6c672f9f )
       RRSIG  TLSA 15 5 300 20600101000000 20260101000000 15738 example.test. (
              09dfdd81QRQlMn+9zG8UTMH3KL+wWs4wyztcXKjkxglHPNoSaCxs5mkV
              m7XUQxfZang/iAYL512Tly5je7cJBQ== )
)").value());
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    async::go(ns.async_serve(u));
    net::dns::options o = {.servers = {u.local_endpoint().to_string()}};
    // the zone's DS as the trust anchor: what its parent would publish
    net::dns::record anchor = net::dns::record::parse(
        "example.test. DS 15738 15 2 "
        "DA046EE95A50A80522EA91EC20D0B43495C2756E566DE5A7F80EC8575D7884BE").value();
    net::dns::validator v({.trust_anchors = {anchor}, .dns = o});
    o.dnssec = true;
    o.validator = v;
    auto a = net::dns::ask("www.example.test.", net::dns::type::a, o).value();
    println("{}", a.security == net::dns::security::secure);
    ns.close();
}
```

Output:

```text
true
```

## See also

- [answer](dns-answer.md)
- [validator](dns-validator/README.md)
- [sgcl::net::dns](dns/README.md)
