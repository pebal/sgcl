[sgcl](../../../README.md) › [net](../../README.md) › [proxy_protocol](../README.md) › [header](README.md)

# sgcl::net::proxy_protocol::header::parse

```cpp
static expected<pair<header, size_t>, io::error> parse(span<const byte> bytes) noexcept;
```

A header of either version at the front of `bytes`, read by the specification's rules, and the number of bytes it
takes; the bytes after it are not looked at. For a transport of the program's own (a datagram, a stream it reads
itself); a [listener](../listen.md) reads the header of its connections by itself.

## Parameters

| Parameter | Description |
|---|---|
| `bytes` | the bytes at the start of a connection, any contiguous memory, read during the call |

## Return value

The header and its size. Or the [io::error](../../../io/error/README.md):

- `io::errc::unexpected_eof` when the bytes end before the header does: more may finish it;
- `net::errc::malformed_proxy_header` for bytes that are no header or a broken one — a v1 line past 107 bytes or
  not ended by `\r\n`, a protocol other than `TCP4`, `TCP6` and `UNKNOWN`, an address of the other family, a port
  past 65535, a field more or less; a v2 version other than 2, a command, family or transport the specification does
  not name, an address block shorter than its family's (for PROXY), a TLV past the block, a CRC32C that does not
  match.

## Complexity

Linear in the header's bytes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/proxy_protocol.h>

using namespace sgcl;

int main() {
    for (string text : {"PROXY TCP4 1.2.3.4 5.6.7.8 1 2\r\n", "PROXY TCP4 1.2.3.4",
                        "PROXY TCP4 ::1 5.6.7.8 1 2\r\n"}) {
        auto r = net::proxy_protocol::header::parse(text.as_span());
        if (r) {
            println("{} in {} bytes", r->first.source, r->second);
        } else {
            println("{}", r.error().message());
        }
    }
}
```

Output:

```text
1.2.3.4:1 in 32 bytes
read PROXY header v1: unexpected end of stream
read PROXY header v1: an address of the protocol's family expected: malformed PROXY protocol header
```

## See also

- [to_bytes](to_bytes.md)
- [header](README.md)
