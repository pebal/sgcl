[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [zone](README.md)

# sgcl::net::dns::zone::records

```cpp
vector<record> records() const;
```

Every record of the zone in DNSSEC's canonical order (RFC 4034 §6.1: by name, the labels compared from the right
without case; by type within a name, the SOA first; by data within an RRset), names absolute, data in canonical presentation.

## Parameters

None.

## Return value

The records ([record](../dns-record/README.md)).

## Complexity

Linear in the records.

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
    for (auto& r : z.records()) {
        println("{} {}", r.name, to_string(r.type));
    }
}
```

Output:

```text
example.test. SOA
example.test. NS
ns1.example.test. A
www.example.test. A
www.example.test. AAAA
```

## See also

- [find](find.md): one RRset
- [to_string](to_string.md): the master file
- [sgcl::net::dns::zone](README.md)
