[sgcl](../../README.md) › [crypto](../README.md) › [pkcs12](README.md)

# sgcl::crypto::pkcs12::signing_key

```cpp
x509::signing_key signing_key() const;
```

The file's key as the module signs with it, an [x509::signing_key](../x509-signing_key/README.md): what
[x509::create_certificate](../x509-create_certificate.md), [cms::sign](../cms-sign.md) and [pkcs12::encode](encode.md)
take, in one line. It holds the file's state, so it stays valid however long it is kept, past this handle and its
copies, and each of its uses is a use of the file's key: after [close](close.md) a signing function answers
[errc::closed](../errc.md), and [encode](encode.md), which has no error to answer with, throws `std::logic_error`; a
signature begun before the close ends with the key it began with. Its
[public_key_der](../x509-signing_key/public_key_der.md) answers after the close: the public half is no secret.

## Parameters

None.

## Return value

The key, holding the file.

## Complexity

Constant.

## Exceptions

`std::logic_error` after [close](close.md) and when called from a destructor the collector runs while the file's state
dies in the same sweep — the closed answer, given before anything else of the file is read, so a closed file without a
key gets it too — and for an open file without a key.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a key and its certificate, written to a file under a password
    auto key = crypto::p256::private_key::generate();
    crypto::x509::certificate_template t;
    t.common_name = "example.test";
    crypto::x509::chain chain;
    chain.push_back(crypto::x509::create_certificate(t, key).value());
    auto file = crypto::pkcs12::encode(key, chain, crypto::secret_text("password").as_span(),
                                       {.friendly_name = "example"});
    auto read = crypto::pkcs12::parse(file, crypto::secret_text("password").as_span());
    // the file's key signs a certificate of its own
    crypto::x509::certificate_template u;
    u.common_name = "again";
    auto again = crypto::x509::create_certificate(u, read->signing_key()).value();
    println("{}", again.subject().to_string());
}
```

Output:

```text
CN=again
```

## See also

- [key_pkcs8](key_pkcs8.md)
- [close](close.md): the end of the file's work
- [sgcl::crypto::pkcs12](README.md)
