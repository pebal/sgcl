[sgcl](../../README.md) › [crypto](../README.md) › [x509](../x509.md) › [certificate](README.md)

# sgcl::crypto::x509::certificate::permitted_ip_ranges, excluded_ip_ranges

```cpp
const vector<ip_range>& permitted_ip_ranges() const noexcept;    // (1)
const vector<ip_range>& excluded_ip_ranges() const noexcept;     // (2)
```

Return the IP subtrees of the nameConstraints:

1. the permitted ones;
2. the excluded ones.

A range is an address and a mask of the same size, the mask ones then zeros: `10.0.0.0/255.0.0.0`. An IPv4-mapped
address of a certificate is its IPv4 address, IPv4 ranges applying to it (Go keeps the 16 bytes and compares them
with IPv6 ranges).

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
#include <sgcl/core.h>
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

// a leaf for www.example.com, issued by the CA of ca_pem
const char* leaf_pem = R"(-----BEGIN CERTIFICATE-----
MIICkzCCAkWgAwIBAgICIAIwBQYDK2VwMIGoMQswCQYDVQQGEwJQTDEUMBIGA1UE
CAwLTWF6b3dpZWNraWUxETAPBgNVBAcMCFdhcnN6YXdhMREwDwYDVQQJDAhQcm9z
dGEgMTEPMA0GA1UEEQwGMDAtMDAxMRYwFAYDVQQKDA1FeGFtcGxlLCBJbmMuMQ0w
CwYDVQQLDAREb2NzMQswCQYDVQQFEwI0MjEYMBYGA1UEAwwPRXhhbXBsZSBEb2Nz
IENBMB4XDTI2MDEwMTAwMDAwMFoXDTM2MDEwMTAwMDAwMFowMjEWMBQGA1UECgwN
RXhhbXBsZSwgSW5jLjEYMBYGA1UEAwwPd3d3LmV4YW1wbGUuY29tMCowBQYDK2Vw
AyEACOK0QZ9l3+KUq5dE14RWTOPbltjhtnPvgEeTSJBRpamjggEGMIIBAjAMBgNV
HRMBAf8EAjAAMA4GA1UdDwEB/wQEAwIHgDApBgNVHSUEIjAgBggrBgEFBQcDAQYI
KwYBBQUHAwIGCisGAQQBgjcKAwwwYgYDVR0RBFswWYIPd3d3LmV4YW1wbGUuY29t
ghEqLmFwaS5leGFtcGxlLmNvbYERYWRtaW5AZXhhbXBsZS5jb22HBAoAAAeGGmh0
dHBzOi8vYXBwLmV4YW1wbGUuY29tL2lkMBMGA1UdIAQMMAowCAYGZ4EMAQICMB0G
A1UdDgQWBBTJgnNQwGozJMEAZ1Bzimov7/OiJDAfBgNVHSMEGDAWgBQfD1WKbZt/
hpSVb+K97uksyngRUjAFBgMrZXADQQCVajTwxc4gBqFIrntyNpf9l2W3o0pD0t+Q
a36iW1CIW/Uv9wasFFePQvIeCtkmV8PT/EgKlhaV/1uNfjgzKg4N
-----END CERTIFICATE-----
)";

int main() {
    crypto::x509::certificate ca = crypto::x509::certificate::from_pem(ca_pem);
    crypto::x509::certificate leaf = crypto::x509::certificate::from_pem(leaf_pem);

    auto bytes = [](const crypto::x509::ip_address& a) {
        vector<int> out;
        for (int i : range(int(a.size))) {
            out.push_back(int(a.bytes[i]));
        }
        return out;
    };
    for (auto& r : ca.permitted_ip_ranges()) {
        println("permitted {} / {}", bytes(r.address), bytes(r.mask));
    }
    for (auto& r : ca.excluded_ip_ranges()) {
        println("excluded {} / {}", bytes(r.address), bytes(r.mask));
    }
    println("{}", ca.permitted_ip_ranges()[0].contains(leaf.ip_addresses()[0]));
}
```

Output:

```text
permitted [10, 0, 0, 0] / [255, 0, 0, 0]
excluded [10, 9, 0, 0] / [255, 255, 0, 0]
true
```

## See also

- [ip_range](../x509-ip_range/README.md): a range and its `contains`
- [ip_addresses](ip_addresses.md): the addresses they apply to
- [sgcl::crypto::x509::certificate](README.md)
