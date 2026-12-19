[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md)

# sgcl::crypto::pkcs11::session

```cpp
#include <sgcl/crypto/pkcs11.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::pkcs11 {
    class session {
    public:
        expected<void, error> login(span<const byte> pin) const noexcept;
        async::task<expected<void, error>> async_login(secret_bytes pin) const noexcept;
        expected<void, error> login_with_reader() const noexcept;
        expected<void, error> logout() const noexcept;

        expected<vector<object>, error> objects() const;
        expected<vector<object>, error> objects(object_class kind) const;
        expected<pkcs11::private_key, error> key(string_view label) const;
        expected<pkcs11::private_key, error> key_by_id(span<const byte> id) const;
        expected<x509::certificate, error> certificate(string_view label) const;
        expected<x509::chain, error> certificates() const;

        expected<private_key, error> generate(x509::key_kind kind, const generate_options& o) const;
        async::task<expected<private_key, error>> async_generate(x509::key_kind kind,
                                                                 generate_options o) const noexcept;
        expected<void, error> store(const x509::certificate& c, string_view label,
                                    span<const byte> id) const;
        expected<void, error> destroy(const object& o) const;
        expected<secret_bytes, error> random(size_t n) const;

        expected<void, error> close() const noexcept;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::pkcs11::session` is a session with a token, opened by [module::open](../pkcs11-module/open.md): it
logs the user in, lists and finds the token's objects, makes key pairs on it, stores certificates, and gives the
[private keys](../pkcs11-private_key/README.md) that sign, decrypt and derive there.

## Rules

- **A handle of one word**: copies share the session, and may be used from several threads at once: a PKCS #11
  session runs one operation at a time, so its calls are serialized.
- **The login is the token's**: logged in through one session, every session of the token is; a user already logged
  in is not an error.
- **Closed** by [close](close.md), or (C_CloseSession) when its state is collected, before its module can be
  finalized and whoever initialized the module; a session of a module closed before ends with the module's
  C_Finalize. A key holds its session, so a session is never closed under a key in use.

## How it works

Each call takes the session's lock, makes its few calls into the module (C_FindObjectsInit, C_FindObjects in
batches of 64, C_FindObjectsFinal; C_GetAttributeValue twice for a value, its length first) and lets the lock go;
nothing is cached. The calls block for as long as the device does: a smart card answers in 100 to 500 ms, an HSM in
about a millisecond. The slow ones have `async_` forms, run on the blocking pool with owned arguments.

## Member functions

| Function | Description |
|---|---|
| [login](login.md) | C_Login as the user; async_login on the blocking pool |
| [login_with_reader](login_with_reader.md) | the PIN entered on the reader's pad |
| [logout](logout.md) | C_Logout |

#### Lookup

| Function | Description |
|---|---|
| [objects](objects.md) | every object, or those of a class |
| [key](key.md) | the private key of a label |
| [key_by_id](key_by_id.md) | the private key of a CKA_ID |
| [certificate](certificate.md) | the certificate of a label |
| [certificates](certificates.md) | every certificate |

#### Modifiers

| Function | Description |
|---|---|
| [generate](generate.md) | a key pair made on the token; async_generate on the blocking pool |
| [store](store.md) | a certificate stored |
| [destroy](destroy.md) | objects destroyed |
| [random](random.md) | random bytes of the token |
| [close](close.md) | C_CloseSession |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::pkcs11::module hsm("/usr/local/lib/softhsm/libsofthsm2.so");
    auto session = hsm.open("signing", true);
    session->login(crypto::secret_text("1234").as_span());
    auto key = session->generate(crypto::x509::key_kind::p256, {.label = "invoices"});
    string invoice = "invoice 2026/10/0001";
    auto sig = key->sign(crypto::hash_id::sha256, invoice.as_span());
    println("{}", key->public_key().p256().verify_digest(crypto::sha256::of(invoice), *sig));

    // a certificate made with the key on the token, stored beside it
    auto cert = crypto::x509::create_certificate({.common_name = "Invoices"}, *key).value();
    session->store(cert, "invoices", key->id());
    println("{}", session->certificate("invoices")->subject().common_name());
}
```

Output:

```text
true
Invoices
```

## See also

- [module](../pkcs11-module/README.md), [private_key](../pkcs11-private_key/README.md)
- [sgcl::crypto::pkcs11](../pkcs11.md)
