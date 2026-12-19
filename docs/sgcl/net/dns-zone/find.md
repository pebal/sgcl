[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [zone](README.md)

# sgcl::net::dns::zone::find

```cpp
vector<record> find(string_view name, dns::type t) const;
```

The RRset of `name` and type `t`: the records of that name and type, empty when there are none (no such name,
or none of the type). A name without its final dot is relative to the origin, `"@"` the origin itself. The name
exactly: no wildcard, no CNAME followed — what a [name_server](../dns-name_server/README.md) answers is its own.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the owner, absolute or relative to the origin |
| `t` | the [type](../dns-type.md) |

## Return value

The records, by their data's canonical order.

## Complexity

Linear in the name's labels and the RRset.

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
    println("{}", z.find("www", net::dns::type::a)[0].data);
    println("{}", z.find("www.example.test.", net::dns::type::mx).size());
}
```

Output:

```text
192.0.2.10
0
```

## See also

- [records](records.md): every record
- [sgcl::net::dns::zone](README.md)
