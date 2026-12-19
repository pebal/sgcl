[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [ds](README.md)

# sgcl::net::dns::ds::of

```cpp
static ds of(string_view owner, const dnskey& key, uint8_t digest_type = 2);    // (1)
static optional<ds> of(const record& r) noexcept;                               // (2)
```

1. The DS of `key` at `owner`, what the parent publishes for it (RFC 4034 §5.1.4): the digest of the owner's name in
   canonical wire form and the key's data, the key's tag and algorithm; `dnssec-dsfromkey` makes the same.
2. The DS of a record: its data read from the presentation form.

## Parameters

| Parameter | Description |
|---|---|
| `owner` | the child zone's name, the key's owner |
| `key` | the child's key-signing key |
| `digest_type` | 2 SHA-256 (the default) or 4 SHA-384 |
| `r` | a record of type DS |

## Return value

1. The DS.
2. The DS, or `nullopt` for a record of another type or data that is not a DS's.

## Complexity

Linear in the size of the key.

## Exceptions

- (1) `invalid_argument` for a digest type other than 2 and 4, or an owner that is not a domain name.
- (2) None.

## Example

```cpp
#include <sgcl/encoding.h>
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
    net::dns::ds d = net::dns::ds::of("dskey.example.com.", key);
    println("{} {}", d.key_tag, encoding::hex::encode(d.digest));  // RFC 4509 §2.3
    auto read = net::dns::ds::of(d.to_record("dskey.example.com.", 86400));
    println("{}", read == d);
}
```

Output:

```text
60485 d4b7d520e7bb5f0f67674a0cceb1e3e0614b93c4f9e99b8383f6a1e4469da50a
true
```

## See also

- [to_record](to_record.md)
- [dnskey::key_tag](../dns-dnskey/key_tag.md)
- [ds](README.md)
