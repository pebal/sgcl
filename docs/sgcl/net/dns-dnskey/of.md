[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [dnskey](README.md)

# sgcl::net::dns::dnskey::of

```cpp
static optional<dnskey> of(const record& r) noexcept;
```

The DNSKEY of a record: its data read from the presentation form (`"257 3 15 L7zf…"`, or RFC 3597's `\# n hex`).

## Parameters

| Parameter | Description |
|---|---|
| `r` | a record of type DNSKEY |

## Return value

The key, or `nullopt` for a record of another type or data that is not a DNSKEY's.

## Complexity

Linear in the size of the record.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    // RFC 4034 §5.4's key of dskey.example.com., key tag 60485
    net::dns::record r = net::dns::record::parse(
        "dskey.example.com. 86400 IN DNSKEY 256 3 5 "
        "AQOeiiR0GOMYkDshWoSKz9XzfwJr1AYtsmx3TGkJaNXVbfi/2pHm822aJ5iI9BMzNXxeYCmZDRD99WYwYqUS"
        "djMmmAphXdvxegXd/M5+X7OrzKBaMbCVdFLUUh6DhweJBjEVv5f2wwjM9XzcnOf+EPbtG9DMBmADjFDc2w/r"
        "ljwvFw==").value();
    net::dns::dnskey key = net::dns::dnskey::of(r).value();
    println("{} {} {}", key.flags, int(key.algorithm), key.public_key.size());
    net::dns::record a = net::dns::record::parse("a.test. A 192.0.2.1").value();
    println("{}", net::dns::dnskey::of(a).has_value());
}
```

Output:

```text
256 5 130
false
```

## See also

- [to_record](to_record.md): the other way
- [dnskey](README.md)
