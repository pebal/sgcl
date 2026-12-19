[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md)

# sgcl::crypto::pkcs11::private_key

```cpp
#include <sgcl/crypto/pkcs11.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::pkcs11 {
    class private_key {
    public:
        using families = sgcl::families<family::signer>;

        [[nodiscard]] static expected<private_key, error> from_uri(const module& m, string_view uri,
                                                                   span<const byte> pin) noexcept;
        [[nodiscard]] static expected<private_key, error> from_uri(string_view uri, span<const byte> pin,
                                                                   const uri_options& o = {}) noexcept;

        x509::key_kind kind() const noexcept;
        const x509::public_key& public_key() const noexcept;
        const string& label() const noexcept;
        const vector<byte>& id() const noexcept;

        expected<vector<byte>, error> sign(span<const byte> message) const;
        expected<vector<byte>, error> sign(hash_id h, span<const byte> message) const;
        expected<vector<byte>, error> sign_digest(hash_id h, span<const byte> digest) const;
        expected<vector<byte>, error> sign_pss(hash_id h, span<const byte> message) const;
        async::task<expected<vector<byte>, error>> async_sign(hash_id h,
                                                              vector<byte> message) const noexcept;
        async::task<expected<vector<byte>, error>> async_sign(vector<byte> message) const noexcept;
        expected<secret_bytes, error> decrypt_oaep(hash_id h, span<const byte> ciphertext) const;
        expected<secret_bytes, error> derive(const req::declares<family::public_key> auto& peer) const;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::pkcs11::private_key` is a private key that stays on a token: the program asks the token to sign,
decrypt or derive with it. Its signatures come in the forms of the module's own keys (an ECDSA signature in DER, as
[p256::private_key](../p256-private_key/README.md) gives it), and [x509::signing_key](../x509-signing_key/README.md)
takes it, so a certificate, a CMS signature or an advanced signature is made with a key on a card or in an HSM as
with a key in a file. It is a member of the signers ([family::signer](../family/signer.md)): `sign(message)` signs as
a key of the module of its kind does, so [tls::identity::from_key](../../net/tls/identity/from_key.md) and
[dkim::signer::from_key](../../net/dkim/signer/from_key.md) take it as they take a key in memory.

## Rules

- **A handle of one word**: a copy shares the key; it holds its session, the session its module. A key takes part in
  the atomics by its word ([atomic](../../core/atomic-handle/README.md)), `atomic<pkcs11::private_key>` and
  `atomic_ref<pkcs11::private_key>`, compared by identity.
- **Its calls are the session's**, serialized; the slow ones have `async_` forms.
- **The digest is made here**, the token signing it (CKM_RSA_PKCS over the DigestInfo, CKM_ECDSA over the digest,
  CKM_RSA_PKCS_PSS with its parameters; EdDSA signs the message, CKM_EDDSA): every token signs this way, many cards
  lacking the combined mechanisms, and a large message never goes to the device.
- **A signer whose signature may fail**: [sign](sign.md) of a message gives an `expected`, since a token may be
  removed or fail, and the key's public half is an [x509::public_key](../x509-public_key/README.md), not a
  [family::verifier](../family/verifier.md). It is no [family::private_key](../family/private_key.md): it has no
  PKCS #8 and no `generate`.
- **Nothing secret passes** but the decrypted or derived secret, into a [secret_bytes](../secret_bytes/README.md); a
  token's key is never exported (its PKCS #8 through `signing_key` is `std::logic_error`).

## How it works

A signature is one C_SignInit and two C_Sign (the length first, then the value) under the session's lock; an ECDSA
signature comes back as r ‖ s and is made DER here. A derivation makes a session object of the shared secret
(extractable, not sensitive), reads its value into plain memory and destroys it. Each call blocks for the device's
own time: 100 to 500 ms on a smart card, about a millisecond on an HSM; `async_sign` waits on the blocking pool.

## Member functions

| Function | Description |
|---|---|
| [from_uri](from_uri.md) | the key an RFC 7512 URI names in the program's module (token, object), or in the module the URI names when the program allows it (static) |

#### Observers

| Function | Description |
|---|---|
| [kind](kind.md) | the key's kind |
| [public_key](public_key.md) | its public half |
| [label](label.md) | CKA_LABEL |
| [id](id.md) | CKA_ID |

#### Operations

| Function | Description |
|---|---|
| [sign](sign.md) | a signature of a message; async_sign on the blocking pool |
| [sign_digest](sign_digest.md) | a signature of a digest |
| [sign_pss](sign_pss.md) | RSASSA-PSS |
| [decrypt_oaep](decrypt_oaep.md) | RSAES-OAEP decryption |
| [derive](derive.md) | ECDH with a peer's key |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::pkcs11::module hsm("/usr/local/lib/softhsm/libsofthsm2.so");
    auto session = hsm.open("signing", true);
    session->login(crypto::secret_text("1234").as_span());
    auto key = session->generate(crypto::x509::key_kind::p256, {.label = "signer"});
    string invoice = "invoice 2026/10/0001";
    auto sig = key->sign(crypto::hash_id::sha256, invoice.as_span());
    println("{}", key->public_key().p256().verify_digest(crypto::sha256::of(invoice), *sig));
}
```

Output:

```text
true
```

## See also

- [session](../pkcs11-session/README.md), [x509::signing_key](../x509-signing_key/README.md)
- [family::signer](../family/signer.md): the family of the keys that sign
- [sgcl::crypto::pkcs11](../pkcs11.md)
