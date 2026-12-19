[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [zone](README.md)

# sgcl::net::dns::zone::apply

```cpp
expected<zone, io::error> apply(const changes& c) const;
```

A new version of the zone: the records of `c.remove` taken out (each one exact: its name, type and data; its TTL
not compared), those of `c.add` put in (an SOA added replaces the old one), the serial `c.serial`, else the current
one plus one (RFC 1982: past 4294967295 comes 0). The new version is checked as a zone is made; this one is never
changed. What [put_zone](../dns-name_server/put_zone.md) takes as the next version, its diff kept for IXFR.

## Parameters

| Parameter | Description |
|---|---|
| `c` | the changes ([changes](../dns-zone-changes.md)); names relative to the origin |

## Return value

The new version, or `net::errc::malformed_zone`: a record to remove that is not there, one out of the zone, CNAME beside other data, no SOA left.

## Complexity

O(n log n) in the zone's records: the version built anew.

## Exceptions

`std::logic_error` when the zone is an empty handle (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::zone z = net::dns::zone::parse(R"(
$ORIGIN example.test.
$TTL 300
@    SOA  ns1 hostmaster 2026100901 3600 600 86400 300
     NS   ns1
ns1  A    192.0.2.1
www  A    192.0.2.10
     AAAA 2001:db8::10
)").value();
    auto next = z.apply({
        .remove = {{.name = "www", .type = net::dns::type::a, .data = "192.0.2.10"}},
        .add = {{.name = "www", .type = net::dns::type::a, .ttl = 300, .data = "192.0.2.11"}},
    });
    println("{} -> {}: {}", z.serial(), next->serial(), next->find("www", net::dns::type::a)[0].data);
    println("{}", z.apply({.remove = {{.name = "nope", .data = "192.0.2.1"}}}).error().message());
}
```

Output:

```text
2026100901 -> 2026100902: 192.0.2.11
apply remove 0: no such record nope.\x093600\x09IN\x09A\x09192.0.2.1: malformed DNS zone
```

## See also

- [changes](../dns-zone-changes.md): what changes
- [put_zone](../dns-name_server/put_zone.md): a version served
- [sgcl::net::dns::zone](README.md)
