[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [validator](README.md)

# sgcl::net::dns::validator::clear

```cpp
void clear() const noexcept;
```

Drops the DNSKEY and DS sets the validator keeps, for every handle of it: the next validation of each zone fetches
them again. For a program that has rolled its keys over, and for tests.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the zones kept.

## Exceptions

None.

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
    auto first = net::dns::ask("www.example.test.", net::dns::type::a, o).value();
    v.clear();  // the next answer fetches the keys again
    auto again = net::dns::ask("www.example.test.", net::dns::type::a, o).value();
    println("{} {}", int(first.security), int(again.security));
    ns.close();
}
```

Output:

```text
1 1
```

## See also

- [validate, async_validate](validate.md)
- [validator](README.md)
