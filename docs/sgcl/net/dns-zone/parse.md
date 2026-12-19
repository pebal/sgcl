[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [zone](README.md)

# sgcl::net::dns::zone::parse

```cpp
static expected<zone, io::error> parse(string_view text, string_view origin = {},
                                       const options& o = {});
```

Reads a zone of a master file's text (RFC 1035 §5.1): the directives `$ORIGIN`, `$TTL` (RFC 2308) and
`$GENERATE` (BIND's: `start-stop[/step]`, `$`, `${offset,width,base}`; at most `o.max_generated` records and new names above their owners in all, 65536 by default); a record's owner as its line's first word, or,
when the line starts with white space, the previous record's; its TTL and class in either order and each optional;
`( … )` across lines; `;` comments; quoted strings; `\X` and `\DDD` escapes; a TTL in seconds or BIND's units (`1w2d3h`).
A record without a TTL takes the last `$TTL`, else the previous record's, else (the SOA itself) its MINIMUM. The
origin is `origin`, else the first `$ORIGIN`'s, else the first record's owner. `$INCLUDE` is [load](load.md)'s: a
text has no directory.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the master file |
| `origin` | the zone's origin; empty: from the text |
| `o` | the [options](../dns-zone-options.md): the records `$GENERATE` may make, 65536 by default |

## Return value

The zone, or `net::errc::malformed_zone` with the line and the reason: `parse zone line 4: CNAME and other data at www.example.test.`.

## Complexity

O(n log n) in the records.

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
    auto z = net::dns::zone::parse(R"($ORIGIN 2.0.192.in-addr.arpa.
@ SOA ns.example. hostmaster.example. 1 3600 600 86400 300
$GENERATE 1-3 $ PTR host$.example.
)");
    println("{}", z->find("2", net::dns::type::ptr)[0].data);
    auto bad = net::dns::zone::parse("$ORIGIN x.\n@ SOA ns h 1 2 3 4 5\nw CNAME a.\nw A 192.0.2.1\n");
    println("{}", bad.error().message());
}
```

Output:

```text
host2.example.
parse zone line 3: CNAME and other data at w.x.: malformed DNS zone
```

## See also

- [load](load.md): from a file
- [options](../dns-zone-options.md)
- [to_string](to_string.md): the text of a zone
- [sgcl::net::dns::zone](README.md)
