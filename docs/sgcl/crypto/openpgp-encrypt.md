[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md)

# sgcl::crypto::openpgp::encrypt

```cpp
expected<vector<byte>, error> encrypt(span<const byte> data,             // (1)
                                      const vector<certificate>& to,
                                      const encrypt_options& o = {});
expected<vector<byte>, error> encrypt(span<const byte> data,             // (2)
                                      const vector<certificate>& to,
                                      const secret_key& signer,
                                      const encrypt_options& o = {});
```

1. `data` encrypted to every certificate of `to`: a random session key of 32 bytes, wrapped in a PKESK v6 to each
   valid encryption subkey of each certificate (X25519 or X448), and the data in a literal data packet sealed into
   SEIPD v2 with AES-256 in OCB (or GCM) in chunks of 64 KiB. Any one of the recipients' secret keys decrypts it.
2. The same, signed by `signer` inside the encryption: a one-pass signature, the literal data and a v6 signature over
   it, so that only a recipient sees who signed.

- (1–2) Armored by default (`-----BEGIN PGP MESSAGE-----`), binary with `o.armor = false`
  ([encrypt_options](openpgp-encrypt_options.md)). Nothing is compressed. Every certificate must be able to take the
  message now ([usable_for_encryption](openpgp-certificate/usable_for_encryption.md)): a v4 certificate, a revoked or
  expired one, or one without an encryption subkey is refused rather than left out.

## How it works

The message is built in memory: the plaintext packets — the literal data, and in (2) the one-pass signature before it
and the signature after it — written once into one block of plain memory of their whole size, zeroed when done, then
sealed chunk by chunk into one block, which is copied into the result: no block that held the plaintext is let go of
unzeroed. One X25519 or X448 exchange and one HKDF per recipient subkey, one AEAD pass over the data; (2) one signature
more. A literal or an encrypted packet whose body passes 2^32 − 1 bytes, more than a five-octet length says, is written
in partial body lengths (RFC 9580 §4.2.1.4): one byte more a GiB. The literal packet's headers go in place between its
body's pieces, with no second copy of the body; the encrypted packet's sealed body is copied into the message. Data of
any size goes through [encrypt_stream](openpgp-encrypt_stream.md), one chunk of memory.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the plaintext, bytes (a text through `as_span()`) |
| `to` | the recipients' certificates, at least one |
| `signer` | the key that signs inside: a v6 key that can sign, valid now |
| `o` | the armor, the AEAD and the file name; [encrypt_options](openpgp-encrypt_options.md) |

## Return value

The message, or an [error](error/README.md): [errc::invalid_key](errc.md) for no recipient or a certificate that cannot
take it, naming its fingerprint; (2) [errc::closed](errc.md) when `signer` was closed
([secret_key::close](openpgp-secret_key/close.md)).

## Complexity

Linear in the size of `data`, and constant per recipient subkey.

## Exceptions

(2) `invalid_argument` when `signer` is revoked or has no v6 signing key valid now.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto ada = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    auto bob = crypto::openpgp::secret_key::generate({.user_ids = {"Bob <bob@example.org>"}});
    vector<crypto::openpgp::certificate> to = {ada.public_certificate(), bob.public_certificate()};
    auto message = crypto::openpgp::encrypt(string("to both of you").as_span(), to);

    // either recipient decrypts it
    vector<crypto::openpgp::secret_key> keys;
    keys.push_back(bob.clone());
    println("{}", string(crypto::openpgp::decrypt(*message, keys)->data.as_span()));

    println("{}", crypto::openpgp::encrypt(string("to nobody").as_span(), {}).error().message());
}
```

Output:

```text
to both of you
OpenPGP: no recipient
```

## See also

- [decrypt](openpgp-decrypt.md): the reverse
- [encrypt_stream](openpgp-encrypt_stream.md): data of any size
- [encrypt_with_password](openpgp-encrypt_with_password.md): under a password
- [sgcl::crypto::openpgp](openpgp.md)
