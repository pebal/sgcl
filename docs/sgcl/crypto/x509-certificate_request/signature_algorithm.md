[sgcl](../../README.md) › [crypto](../README.md) › [x509](../x509.md) › [certificate_request](README.md)

# sgcl::crypto::x509::certificate_request::signature_algorithm

```cpp
SGCL_INLINE_HOT x509::signature_algorithm signature_algorithm() const noexcept;
```

The algorithm the request is signed with ([signature_algorithm](../x509-signature_algorithm.md)); `unknown` for one
the module does not name.

## Parameters

None.

## Return value

The algorithm.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

crypto::x509::certificate_request request() {
    auto key = crypto::p256::private_key::generate();
    crypto::x509::certificate_request_template t;
    t.common_name = "example.com";
    t.organization = {"Example, Inc."};
    t.dns_names = {"example.com", "www.example.com"};
    t.ip_addresses = {{.bytes = {byte(192), byte(0), byte(2), byte(1)}, .size = 4}};
    t.email_addresses = {"admin@example.com"};
    t.uris = {"https://example.com/"};
    return crypto::x509::create_certificate_request(t, key).value();
}

int main() {
    auto csr = request();
    using crypto::x509::signature_algorithm;
    println("{}", csr.signature_algorithm() == signature_algorithm::ecdsa_with_sha256);
}
```

Output:

```text
true
```

## See also

- [check_signature](check_signature.md)
- [sgcl::crypto::x509::certificate_request](README.md)
