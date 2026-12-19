[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [dnskey](README.md)

# sgcl::net::dns::dnskey::to_record

```cpp
record to_record(string_view owner, uint32_t ttl) const;
```

The record of the key at `owner`: a DNSKEY [record](../dns-record/README.md) with its data in presentation form, for a
zone, a trust anchor of a [validator](../dns-validator/README.md) or a file.

## Parameters

| Parameter | Description |
|---|---|
| `owner` | the zone's name |
| `ttl` | the record's TTL in seconds |

## Return value

The record.

## Complexity

Linear in the size of the key.

## Exceptions

`invalid_argument` when `owner` is not a domain name.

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
    net::dns::record r = key.to_record("example.test.", 3600);
    println("{}", r.data);
    println("{}", net::dns::dnskey::of(r) == key);
}
```

Output:

```text
257 3 15 L7zfwbU4KsKHIQBjFMkRuyUuRx38esRnfVbwAttnJfk=
true
```

## See also

- [of](of.md): the other way
- [dnskey](README.md)
