[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [zone](README.md)

# sgcl::net::dns::zone::zone

```cpp
zone() noexcept;                                            // (1)
zone(string_view origin, const vector<record>& records);    // (2)
zone(const zone& other) noexcept;                           // (3), implicitly declared
```

1. An empty handle: `operator bool` is false, and every other operation but `==` throws `std::logic_error`
   ([the empty handle](README.md#rules)); a zone is given to it by an assignment.
2. The zone of the records under `origin`: their names relative to the origin where they have no final dot, the
   checks of a zone made (the class's [rules](README.md#rules)), an SOA made when none is given.
3. A copy: the same version. A move copies it too: a moved-from zone is the same zone.

## Parameters

| Parameter | Description |
|---|---|
| `origin` | the zone's origin, `"example.com."` |
| `records` | its records ([record](../dns-record/README.md)), in any order |

## Complexity

- (1), (3) Constant.
- (2) O(n log n) in the records: sorted into canonical order once.

## Exceptions

- (2) `invalid_argument` for a bad record or a zone that does not check, its message the record's index and the reason.
- (1), (3) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::zone z("home.arpa.", {
        {.name = "nas", .type = net::dns::type::a, .ttl = 60, .data = "192.168.1.20"},
        {.name = "_smb._tcp", .type = net::dns::type::srv, .ttl = 60, .data = "0 0 445 nas"},
    });
    println("{}", z.find("@", net::dns::type::soa)[0].data);
    try {
        net::dns::zone bad("home.arpa.", {{.name = "x", .type = net::dns::type::mx, .data = "10"}});
    } catch (const std::invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
home.arpa. hostmaster.home.arpa. 1 3600 600 86400 3600
zone home.arpa. record 0: MX needs a name: malformed DNS zone
```

## See also

- [parse](parse.md): a zone of a master file
- [sgcl::net::dns::zone](README.md)
