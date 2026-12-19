[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [zone](README.md)

# sgcl::net::dns::zone::serial

```cpp
uint32_t serial() const;
```

The serial of the zone's SOA (RFC 1035 §3.3.13): what secondaries compare, with RFC 1982's arithmetic, to know a version is newer.

## Parameters

None.

## Return value

The serial.

## Complexity

Constant.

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
    println("{}", z.serial());
}
```

Output:

```text
2026100901
```

## See also

- [records](records.md): the records
- [sgcl::net::dns::zone](README.md)
