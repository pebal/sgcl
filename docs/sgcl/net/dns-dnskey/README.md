[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › dnskey

# sgcl::net::dns::dnskey

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        struct dnskey {
            uint16_t flags = 257;
            uint8_t protocol = 3;
            uint8_t algorithm = 13;
            vector<byte> public_key;

            uint16_t key_tag() const noexcept;
            static optional<dnskey> of(const record& r) noexcept;
            record to_record(string_view owner, uint32_t ttl) const;

            friend bool operator==(const dnskey&, const dnskey&) noexcept = default;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::dnskey` is the data of a DNSKEY record (RFC 4034 §2): a zone's public key, as DNSSEC validation
reads it and as a program writes one into a zone or a trust anchor. A value of fields: [of](of.md) reads one from a
[record](../dns-record/README.md), [to_record](to_record.md) writes one, [key_tag](key_tag.md) gives the tag that
RRSIG and DS records name it by, and [ds::of](../dns-ds/of.md) makes the parent's DS of it.

## Member objects

| Member | Description |
|---|---|
| `flags` | 256 a zone key; 257 a zone key with SEP, a key-signing key (the default); +128 REVOKE (RFC 5011) |
| `protocol` | always 3 (RFC 4034 §2.1.2) |
| `algorithm` | 8 RSASHA256, 10 RSASHA512, 13 ECDSAP256SHA256 (the default), 14 ECDSAP384SHA384, 15 ED25519; validation takes these, and treats RSA/SHA-1 (5, 7) as unsupported (RFC 8624) |
| `public_key` | the key's bytes in the algorithm's format (RFC 3110, RFC 6605, RFC 8080) |

## Member functions

| Function | Description |
|---|---|
| [key_tag](key_tag.md) | the key's tag (RFC 4034 Appendix B) |
| [of](of.md) | the DNSKEY of a record, or `nullopt` (static) |
| [to_record](to_record.md) | the record of the key at an owner |
| [operator==](operator_cmp.md) | whether two keys are the same |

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
    println("{} {}", key.key_tag(), key.to_record("example.test.", 300).to_string());
}
```

Output:

```text
15738 example.test.	300	IN	DNSKEY	257 3 15 L7zfwbU4KsKHIQBjFMkRuyUuRx38esRnfVbwAttnJfk=
```

## See also

- [ds](../dns-ds/README.md): the parent's record of a key
- [validator](../dns-validator/README.md): what reads the keys
- [sgcl::net::dns](../dns/README.md)
