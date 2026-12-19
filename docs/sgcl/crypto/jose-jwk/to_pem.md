[sgcl](../../README.md) › [crypto](../README.md) › [jose](../jose.md) › [jwk](README.md)

# sgcl::crypto::jose::jwk::to_pem

```cpp
secret_text to_pem() const;
```

A private key's PKCS #8 in PEM (`PRIVATE KEY`), as the key types' own `to_pem` write it: text that is a secret, in a
[secret_text](../secret_text/README.md), plain memory zeroed when it goes, never managed memory. The program reads
it where it uses it, `as_string_view()` where text is read ([from_pem](from_pem.md) takes it), `as_span()` where bytes
are, and hands its storage on with `into_bytes()` where a `secret_bytes` is asked for.

## Parameters

None.

## Return value

The PEM, in a `secret_text`.

## Complexity

Linear in the size of the key.

## Exceptions

`std::logic_error` for a public key, an oct key and a key after [close](close.md).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::jose::jwk::generate(crypto::jose::algorithm::eddsa);
    auto pem = key.to_pem();
    println("{}", crypto::jose::jwk::from_pem(pem.as_string_view())->thumbprint() == key.thumbprint());
}
```

Output:

```text
true
```

## See also

- [from_pem](from_pem.md): the other way
- [sgcl::crypto::jose::jwk](README.md)
