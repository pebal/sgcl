[sgcl](../../README.md) › [crypto](../README.md) › [x509](../x509.md) › [certificate_request](README.md)

# sgcl::crypto::x509::certificate_request::uris

```cpp
SGCL_INLINE_HOT const vector<string>& uris() const noexcept;
```

The URIs of the subjectAltName asked for.

## Parameters

None.

## Return value

The URIs.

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
    println("{}", csr.uris()[0]);
}
```

Output:

```text
https://example.com/
```

## See also

- [dns_names](dns_names.md)
- [sgcl::crypto::x509::certificate_request](README.md)
