[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › tlsa

# sgcl::net::dns::tlsa

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        struct tlsa {
            tlsa_usage usage = tlsa_usage::dane_ee;
            tlsa_selector selector = tlsa_selector::spki;
            tlsa_matching matching = tlsa_matching::sha256;
            vector<byte> data;

            static tlsa of(const crypto::x509::certificate& c,
                           tlsa_usage u = tlsa_usage::dane_ee,
                           tlsa_selector s = tlsa_selector::spki,
                           tlsa_matching m = tlsa_matching::sha256);
            static optional<tlsa> of(const record& r) noexcept;
            bool matches(const crypto::x509::certificate& c) const noexcept;
            record to_record(string_view owner, uint32_t ttl) const;

            friend bool operator==(const tlsa&, const tlsa&) noexcept = default;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::tlsa` is a TLSA record (RFC 6698, DANE): what a server's certificate chain must match, published in
DNS under `_<port>._<protocol>.<host>` and trusted because DNSSEC signs it. Its [usage](../dns-tlsa_usage.md) says
which certificate and how it counts, its [selector](../dns-tlsa_selector.md) whether the certificate or its key is
matched, its [matching](../dns-tlsa_matching.md) type whether by the bytes or a digest. A client gets the records of
a service from [dns::lookup_tlsa](../dns/lookup_tlsa.md), validated, and gives them to TLS as
[tls::config](../tls/config.md)`::dane`; a server's owner makes its record with [of](of.md). The usual record is
"3 1 1", DANE-EE of the key's SHA-256: the server's own key, whatever its name, issuer and dates.

## Member objects

| Member | Description |
|---|---|
| `usage` | how the certificate counts ([tlsa_usage](../dns-tlsa_usage.md)); `dane_ee` by default |
| `selector` | the whole certificate or its SubjectPublicKeyInfo ([tlsa_selector](../dns-tlsa_selector.md)); `spki` by default |
| `matching` | the bytes themselves, their SHA-256 or SHA-512 ([tlsa_matching](../dns-tlsa_matching.md)); `sha256` by default |
| `data` | what is matched: the selected bytes, or their digest |

## Member functions

| Function | Description |
|---|---|
| [of](of.md) | the record of a certificate, or the TLSA of a record (static) |
| [matches](matches.md) | whether a certificate matches the selector, the matching type and the data |
| [to_record](to_record.md) | the record at an owner |
| [operator==](operator_cmp.md) | whether two records are the same |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    auto leaf = crypto::x509::certificate::from_pem(
        io::read_text("tests/net/tls_testdata/ecdsa.pem")).value();
    net::dns::tlsa t = net::dns::tlsa::of(leaf);
    println("{}", t.to_record("_443._tcp.www.example.test.", 3600).to_string());
}
```

Output:

```text
_443._tcp.www.example.test.	3600	IN	TLSA	3 1 1 ED422CDA6171562C6556732AF6EE3DAB87A1C2A5CBD682B60FEA872B6C672F9F
```

## See also

- [lookup_tlsa, async_lookup_tlsa](../dns/lookup_tlsa.md): a service's records, validated
- [tls::config](../tls/config.md): `dane`, the records a client's handshake checks
- [smtp::options](../smtp/options.md): `dane`, DANE for mail
- [sgcl::net::dns](../dns/README.md)
