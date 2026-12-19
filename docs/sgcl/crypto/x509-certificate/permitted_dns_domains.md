[sgcl](../../README.md) › [crypto](../README.md) › [x509](../x509.md) › [certificate](README.md)

# sgcl::crypto::x509::certificate::permitted_dns_domains, excluded_dns_domains

```cpp
const vector<string>& permitted_dns_domains() const noexcept;    // (1)
const vector<string>& excluded_dns_domains() const noexcept;     // (2)
```

Return the DNS subtrees of the nameConstraints:

1. the permitted ones;
2. the excluded ones.

A subtree `example.com` covers `example.com` and every name below it, `www.example.com`; `.example.com` only the names
below it. A wildcard name is excluded when it could match an excluded subtree. A `dNSName` of a certificate with a
trailing dot cannot be checked under a CA with name constraints, and fails.

A CA's name constraints (RFC 5280 §4.2.1.10, checked as RFC 5280 has them; where Go differs, [verify](verify.md) says)
apply to every name of every certificate below it, intermediates' too, but a self-issued intermediate's (a CA's new
key signed by its old one, RFC 5280 §6.1.3). A permitted list of a kind lets through only what one of its entries
covers, an excluded one stops what any covers, and a kind no list names passes. A subtree whose minimum is not zero,
or which has a maximum, is not processed: a critical nameConstraints with one is unhandled.

## Parameters

None.

## Return value

The subtrees, in the order of the certificate; empty when there are none of the kind.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

// a CA with name constraints, issued by the tree's test CA
const char* ca_pem = R"(-----BEGIN CERTIFICATE-----
MIICnDCCAkGgAwIBAgICEAEwCgYIKoZIzj0EAwIwFzEVMBMGA1UEAwwMc2djbCB0
ZXN0IENBMB4XDTI2MDEwMTAwMDAwMFoXDTQ2MDEwMTAwMDAwMFowgagxCzAJBgNV
BAYTAlBMMRQwEgYDVQQIDAtNYXpvd2llY2tpZTERMA8GA1UEBwwIV2Fyc3phd2Ex
ETAPBgNVBAkMCFByb3N0YSAxMQ8wDQYDVQQRDAYwMC0wMDExFjAUBgNVBAoMDUV4
YW1wbGUsIEluYy4xDTALBgNVBAsMBERvY3MxCzAJBgNVBAUTAjQyMRgwFgYDVQQD
DA9FeGFtcGxlIERvY3MgQ0EwKjAFBgMrZXADIQB9rx1X8uCF/nApxoz2hsDLgz4i
+FcJdyJ+hTOEBpfWNaOCARgwggEUMBIGA1UdEwEB/wQIMAYBAf8CAQAwDgYDVR0P
AQH/BAQDAgEGMIGYBgNVHR4BAf8EgY0wgYqgOjANggtleGFtcGxlLmNvbTAKhwgK
AAAA/wAAADANgQtleGFtcGxlLmNvbTAOhgwuZXhhbXBsZS5jb22hTDAUghJzZWNy
ZXQuZXhhbXBsZS5jb20wCocICgkAAP//AAAwEoEQYm9zc0BleGFtcGxlLmNvbTAU
hhJzZWNyZXQuZXhhbXBsZS5jb20wEwYDVR0gBAwwCjAIBgZngQwBAgIwHQYDVR0O
BBYEFB8PVYptm3+GlJVv4r3u6SzKeBFSMB8GA1UdIwQYMBaAFKCaIw2saHcTbsTD
6EYMC34TuF8RMAoGCCqGSM49BAMCA0kAMEYCIQCR0VoikrXXxo8rNKytUP4iXQbD
JWlNLDxoB4FyfALj9QIhAKEUOq8FQzB3eNBQRdmC8hG/O8RZUMz2abpAQkQTjEtG
-----END CERTIFICATE-----
)";

int main() {
    crypto::x509::certificate ca = crypto::x509::certificate::from_pem(ca_pem);

    println("{} {}", ca.permitted_dns_domains(), ca.excluded_dns_domains());
}
```

Output:

```text
["example.com"] ["secret.example.com"]
```

## See also

- [dns_names](dns_names.md): the names they apply to
- [verify](verify.md): `reason::name_constraints`
- [sgcl::crypto::x509::certificate](README.md)
