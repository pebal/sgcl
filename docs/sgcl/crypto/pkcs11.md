[sgcl](../README.md) › [crypto](README.md)

# sgcl::crypto::pkcs11

```cpp
#include <sgcl/crypto/pkcs11.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::pkcs11 {
    struct slot;
    struct token_info;
    enum class object_class : uint8_t;
    struct object;
    struct generate_options;
    class module;
    class session;
    struct uri_options;
    class private_key;
}
```

`sgcl::crypto::pkcs11` is PKCS #11, the OASIS Cryptographic Token Interface (v2.40 and 3.x): the program loads the
provider library of a smart card, a USB token or a hardware security module — SoftHSM, OpenSC, YubiKey's ykcs11, the
clients of Thales, Utimaco or AWS CloudHSM — and the keys stay on the device, which signs, decrypts and derives with
them: the qualified signatures of eIDAS (made on a qualified device), the keys of a CA or of a TLS server in an HSM.
Java's SunPKCS11, .NET's Pkcs11Interop, Go's `crypto11` and OpenSSL's pkcs11 provider do the same. The Cryptoki ABI
is declared here from the specification: no vendor's header, no SDK. **The implementation has not been through an
independent audit.**

## Rules

- **Three handles**, each of one word: a [module](pkcs11-module/README.md) loaded and initialized, a
  [session](pkcs11-session/README.md) with one of its tokens, a [private_key](pkcs11-private_key/README.md) on that
  token; a key holds its session, a session its module, so nothing is closed under a key in use.
- **The calls block** for as long as the device takes (a card 100 to 500 ms, an HSM about a millisecond); the slow ones
  have `async_` forms on the blocking pool, their arguments owned.
- **Signatures in the module's own forms** (ECDSA in DER, as `p256::private_key::sign`), the digest made here and only
  it sent to the device; [x509::signing_key](x509-signing_key/README.md) takes a token's key, so certificates, CMS and
  the advanced signatures are made with it. The key is a member of the signers ([family::signer](family/signer.md)), so
  [net::tls::identity::from_key](../net/tls/identity/from_key.md) and
  [net::dkim::signer::from_key](../net/dkim/signer/from_key.md) take it too.
- **Errors** are [crypto::error](error/README.md) with the CKR named: a wrong PIN `errc::authentication`; a PIN
  locked, a token absent or removed, a session or module closed, a device error `errc::unavailable`; a mechanism or a
  key type the token does not have `errc::unsupported`; nothing found `errc::not_found`.
- **Not here**: symmetric keys on the token (AES and HMAC inside an HSM), wrapping and unwrapping, the token's
  administration (C_InitToken, C_SetPIN), slot events.
- **Platforms**: tested on macOS arm64 against a test token over OpenSSL; Linux (the same code) and Windows (4-byte
  `CK_ULONG`, structures packed to 1, as the specification has it) are written from the specification and untested
  here.

## Member types

| Type | Definition |
|---|---|
| [slot](pkcs11-slot.md) | a slot of the module and what it says of itself |
| [token_info](pkcs11-token_info.md) | a token's description: label, model, serial number, flags |
| [object_class](pkcs11-object_class.md) | the class of an object (an enumeration) |
| [object](pkcs11-object.md) | an object a session lists: class, label, id, a key's kind |
| [generate_options](pkcs11-generate_options.md) | the label, id, size and lifetime of a key pair made on the token |
| [module](pkcs11-module/README.md) | a provider library, loaded and initialized: its slots and tokens |
| [private_key](pkcs11-private_key/README.md) | a private key on a token: signs, decrypts, derives there |
| [session](pkcs11-session/README.md) | a session with a token: login, objects, key pairs, certificates |
| [uri_options](pkcs11-uri_options.md) | whether a URI's `module-path` is loaded ([private_key::from_uri](pkcs11-private_key/from_uri.md)) |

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

    // a certificate made with the key on the token
    auto cert = crypto::x509::create_certificate({.common_name = "Invoices"}, *key).value();
    session->store(cert, "invoices", key->id());
    println("{}", session->certificates()->size());
}
```

Output:

```text
true
1
```

## See also

- [x509::signing_key](x509-signing_key/README.md): a token's key signs certificates and CMS
- [pkcs12](pkcs12/README.md): a key in a file under a password
