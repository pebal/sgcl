[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [record](README.md)

# sgcl::net::dns::record::parse

```cpp
static expected<record, io::error> parse(string_view line);
```

Reads a record of a master-file line: `"www.example.com. 300 IN A 192.0.2.1"`. The owner's name first; then the
TTL and the class, in either order and each optional (TTL 3600, class IN; BIND's units, `1h30m`, taken); the type's
mnemonic or `TYPEnnn`; its data in the type's presentation form, or RFC 3597's generic `\# n hex`. Names without
their final dot are relative to the root. The record given back has its data in canonical presentation.

## Parameters

| Parameter | Description |
|---|---|
| `line` | one line of a master file, without a directive |

## Return value

The record, or `net::errc::malformed_zone` with the reason: `"parse DNS record: MX: not a number of 0..65535 \"mx.\""`.

## Complexity

Linear in the line.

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
    auto r = net::dns::record::parse("example.com. IN 1h CAA 0 issue \"letsencrypt.org\"");
    println("{} {} {}", r->ttl, to_string(r->type), r->data);
    auto bad = net::dns::record::parse("example.com. MX mail.example.com.");
    println("{}", bad.error().message());
}
```

Output:

```text
3600 CAA 0 issue "letsencrypt.org"
parse DNS record MX: not a number of 0..65535 "mail.example.com.": malformed DNS zone
```

## See also

- [to_string](to_string.md): the line of a record
- [zone::parse](../dns-zone/parse.md): a whole master file
- [sgcl::net::dns::record](README.md)
