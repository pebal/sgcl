[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [dnskey](README.md)

# sgcl::net::dns::dnskey::key_tag

```cpp
uint16_t key_tag() const noexcept;
```

The key's tag (RFC 4034 Appendix B): a 16-bit sum over the record's data, which RRSIG and DS records name the key by.
Tags collide: validation tries at most four keys of one tag and algorithm for one signature.

## Parameters

None.

## Return value

The tag.

## Complexity

Linear in the size of the key.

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
    println("{}", key.key_tag());
}
```

Output:

```text
60485
```

## See also

- [ds::of](../dns-ds/of.md): the DS names the key by its tag
- [dnskey](README.md)
