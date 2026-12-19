[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [ds](README.md)

# sgcl::net::dns::ds::to_record

```cpp
record to_record(string_view owner, uint32_t ttl) const;
```

The record of the DS at `owner`, the child zone's name: a DS [record](../dns-record/README.md) with its data in
presentation form, for the parent's zone or a trust anchor.

## Parameters

| Parameter | Description |
|---|---|
| `owner` | the child zone's name |
| `ttl` | the record's TTL in seconds |

## Return value

The record.

## Complexity

Linear in the size of the digest.

## Exceptions

`invalid_argument` when `owner` is not a domain name, or the digest is empty.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::dnskey key = {.flags = 257, .algorithm = 15,
                            .public_key = encoding::base64::standard.decode(
                                "L7zfwbU4KsKHIQBjFMkRuyUuRx38esRnfVbwAttnJfk=").value()};
    net::dns::record r = net::dns::ds::of("example.test.", key).to_record("example.test.", 86400);
    println("{} {}", r.name, r.ttl);
}
```

Output:

```text
example.test. 86400
```

## See also

- [of](of.md)
- [ds](README.md)
