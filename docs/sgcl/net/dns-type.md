[sgcl](../README.md) › [net](README.md) › [dns](dns/README.md) › type

# sgcl::net::dns::type

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        enum class type : uint16_t {
            a = 1, ns = 2, cname = 5, soa = 6, ptr = 12, hinfo = 13, mx = 15, txt = 16, rp = 17,
            aaaa = 28, loc = 29, srv = 33, naptr = 35, cert = 37, dname = 39,
            ds = 43, sshfp = 44, ipseckey = 45, rrsig = 46, nsec = 47, dnskey = 48, dhcid = 49,
            nsec3 = 50, nsec3param = 51, tlsa = 52, smimea = 53, cds = 59, cdnskey = 60,
            openpgpkey = 61, csync = 62, zonemd = 63, svcb = 64, https = 65, spf = 99,
            eui48 = 108, eui64 = 109, ixfr = 251, axfr = 252, any = 255, uri = 256, caa = 257
        };
    };
}
```

`sgcl::net::dns::type` is the type of a resource record, by its number in IANA's registry: the types a
[record](dns-record/README.md) is read and written in its own presentation form for, and the questions' AXFR, IXFR and
ANY. Any other number is a type too, `dns::type(65280)`, written `TYPE65280` with the generic data of RFC 3597
(`\# 2 abcd`): the obsolete types (MD, MF, WKS, A6...) load, serve and transfer that way.
[to_string](to_string.md) gives a type's mnemonic.

| Value | Description |
|---|---|
| `a`, `aaaa` | an IPv4 address (RFC 1035), an IPv6 address (RFC 3596) |
| `ns`, `cname`, `ptr`, `dname` | a name: a zone's server, the canonical name of an alias, an address's name, a subtree's new name (RFC 6672) |
| `soa` | the start of a zone's authority: its primary, its mailbox, serial, refresh, retry, expire, minimum |
| `mx`, `srv`, `naptr`, `uri` | a mail exchanger; a service's server (RFC 2782); a rewrite rule (RFC 3403); a URI of a service (RFC 7553) |
| `txt`, `spf`, `hinfo`, `rp` | character-strings: text; SPF's old type (RFC 7208 §3.1 retires it); host information; a responsible person |
| `loc` | a location (RFC 1876) |
| `caa`, `tlsa`, `smimea`, `sshfp`, `cert`, `ipseckey`, `openpgpkey`, `dhcid` | what may issue certificates (RFC 8659); TLS's and S/MIME's certificates (DANE, RFC 6698, RFC 8162); an SSH key's fingerprint (RFC 4255); a certificate (RFC 4398); an IPsec key (RFC 4025); an OpenPGP key (RFC 7929); DHCP's identifier (RFC 4701) |
| `ds`, `dnskey`, `rrsig`, `nsec`, `nsec3`, `nsec3param`, `cds`, `cdnskey`, `csync` | DNSSEC's (RFC 4034, RFC 5155) and its child-to-parent records (RFC 7344, RFC 7477) |
| `zonemd` | a zone's digest (RFC 8976) |
| `svcb`, `https` | service bindings (RFC 9460) |
| `eui48`, `eui64` | a link-layer address (RFC 7043) |
| `ixfr`, `axfr`, `any` | questions only: an incremental transfer, a whole one, every type |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    println("{} {} {}", to_string(net::dns::type::https), to_string(net::dns::type(65280)), int(net::dns::type::caa));
}
```

Output:

```text
HTTPS TYPE65280 257
```

## See also

- [record](dns-record/README.md): a record of a type
- [to_string](to_string.md): the mnemonic
- [rcode](dns-rcode.md), [transport](dns-transport.md)
