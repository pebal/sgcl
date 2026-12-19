[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › ds

# sgcl::net::dns::ds

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        struct ds {
            uint16_t key_tag = 0;
            uint8_t algorithm = 13;
            uint8_t digest_type = 2;
            vector<byte> digest;

            static ds of(string_view owner, const dnskey& key, uint8_t digest_type = 2);
            static optional<ds> of(const record& r) noexcept;
            record to_record(string_view owner, uint32_t ttl) const;

            friend bool operator==(const ds&, const ds&) noexcept = default;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::ds` is the data of a DS record (RFC 4034 §5): the digest of a child zone's key-signing key, which the
parent publishes and signs, the link of a chain of trust; and the usual form of a trust anchor (the root's is IANA's
DS). A value of fields: [of](of.md) makes the DS of a key or reads one from a record, [to_record](to_record.md)
writes one.

## Member objects

| Member | Description |
|---|---|
| `key_tag` | the tag of the key it is the digest of ([dnskey::key_tag](../dns-dnskey/key_tag.md)) |
| `algorithm` | the key's algorithm |
| `digest_type` | 2 SHA-256 (the default), 4 SHA-384; 1 SHA-1 is read and checked, never made |
| `digest` | the digest of the owner's name in wire form and the key's data |

## Member functions

| Function | Description |
|---|---|
| [of](of.md) | the DS of a key at an owner, or the DS of a record (static) |
| [to_record](to_record.md) | the record of the DS at an owner |
| [operator==](operator_cmp.md) | whether two DS are the same |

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
    net::dns::ds d = net::dns::ds::of("example.test.", key);
    println("{}", d.to_record("example.test.", 3600).to_string());
}
```

Output:

```text
example.test.	3600	IN	DS	15738 15 2 DA046EE95A50A80522EA91EC20D0B43495C2756E566DE5A7F80EC8575D7884BE
```

## See also

- [dnskey](../dns-dnskey/README.md): the key
- [validator::options](../dns-validator-options.md): trust anchors
- [sgcl::net::dns](../dns/README.md)
