[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [zone](README.md)

# sgcl::net::dns::zone::to_string

```cpp
string to_string() const;
```

The zone as a master file: `$ORIGIN`, then a line per record in canonical order: its owner, its TTL, class and
type, and its data in canonical presentation. Every name of a line, the owner and the names in the data, is relative
to `$ORIGIN`: `@` for the origin, absolute with its dot outside it. The origin is matched at a label boundary:

- without regard to case, as DNS compares names (RFC 4343), for the owners and for the names in the data of the
  types whose canonical form lowercases names (RFC 4034 §6.2: NS, CNAME, SOA, PTR, MX, SRV, RRSIG's signer and the
  others it lists, but NSEC, which RFC 6840 §5.1 takes out). Such a name ending in the origin in another case is
  written relative too: read back, its origin part takes the apex's case, while its own labels keep theirs.
- by its bytes for the names in the data of every other type (NSEC's next name, the SVCB and HTTPS target, the
  IPSECKEY gateway). Their case is part of the record: two names differing only in case are two records, and a
  signature covers the case (RFC 6840 §5.1). Such a name giving the origin in another case is written whole and
  reads back byte for byte.

A record of the same owner as the line before has a blank owner: its line starts with a tab. [parse](parse.md) reads
the text back into the same records, and the text written again is the same text; a secondary keeps its zone in a
file so.

The text is about as long as the master file written the same way: the origin once, an owner once for a run of its
records. Two classes write a whole name on each of their lines. The text has one `$ORIGIN`, so a name the file read
had below a long inner `$ORIGIN` of a short zone origin is written whole, relative to the zone's origin. And a name
matched by its bytes whose origin part is in another case than the apex's name is written whole: a line
`ab NSEC a A` of 12 bytes under an origin of 251 bytes written as `\DDD` writes 1 006, about 84 times its input.

## Parameters

None.

## Return value

The master file's text.

## Complexity

Linear in the records and their text.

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
    print("{}", z.to_string());
}
```

Output:

```text
$ORIGIN example.test.
@	300	IN	SOA	ns1 hostmaster 2026100901 3600 600 86400 300
	300	IN	NS	ns1
ns1	300	IN	A	192.0.2.1
www	300	IN	A	192.0.2.10
	300	IN	AAAA	2001:db8::10
```

## See also

- [parse](parse.md): the text read
- [sgcl::net::dns::zone](README.md)
