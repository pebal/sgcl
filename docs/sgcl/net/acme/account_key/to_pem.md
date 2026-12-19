[sgcl](../../../README.md) › [net](../../README.md) › [acme](../README.md) › [account_key](README.md)

# sgcl::net::acme::account_key::to_pem

```cpp
crypto::secret_text to_pem() const;
```

The key as PEM, `PRIVATE KEY` over its PKCS #8, as Go and OpenSSL write it: a
[crypto::secret_text](../../../crypto/secret_text/README.md), the form of a secret that is text, as every key's `to_pem`
of crypto gives it: never managed memory, zeroed when it goes; its bytes through `as_span()`, for `io::write_file` with
permissions 0600.

## Parameters

None.

## Return value

The PEM text.

## Complexity

Linear in the size of the key.

## Exceptions

`std::logic_error` after [close](close.md).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/acme.h>

using namespace sgcl;

int main() {
    net::acme::account_key key;
    crypto::secret_text pem = key.to_pem();
    println("{}", pem.as_string_view().substr(0, 27));
}
```

Output:

```text
-----BEGIN PRIVATE KEY-----
```

## See also

- [from_pem](from_pem.md)
- [sgcl::net::acme::account_key](README.md)
