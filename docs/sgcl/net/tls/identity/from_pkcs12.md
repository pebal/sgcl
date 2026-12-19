[sgcl](../../../README.md) › [net](../../README.md) › [tls](../README.md) › [identity](README.md)

# sgcl::net::tls::identity::from_pkcs12

```cpp
static expected<identity, io::error> from_pkcs12(const slice<const byte>& file,           // (1)
                                                 span<const byte> password) noexcept;
static expected<identity, io::error> from_pkcs12(const crypto::pkcs12& file) noexcept;    // (2)
```

An identity of a PKCS #12 file (a `.p12`, a `.pfx`): its chain, the leaf first, and its key, which must be the leaf's.
What Go's `tls.X509KeyPair` is for PEM, for the files Windows and Java export; the key goes from the file's plain
memory into the identity's, never through managed memory.

1. The file's bytes, read under its password ([crypto::pkcs12::parse](../../../crypto/pkcs12/parse.md)). The password
   is a secret: the program holds it in a [crypto::secret_text](../../../crypto/secret_text/README.md) and passes its
   bytes, `as_span()`, read during the call. The file read from them is the call's own and is closed when the call
   ends, whatever it answers: its copy of the key is zeroed then, not at a collection.
2. A file read. The identity keeps a copy of the file's key: a later
   [close](../../../crypto/pkcs12/close.md) of the file leaves it alone, and a file closed before the call is its
   error.

## Parameters

| Parameter | Description |
|---|---|
| `file` | the file's bytes, or the file read |
| `password` | the file's password, the bytes of a `crypto::secret_text` |

## Return value

The identity, or an [io::error](../../../io/error/README.md) of op `identity`: the errors of
[crypto::pkcs12::parse](../../../crypto/pkcs12/parse.md) (a wrong password, or (1) a file without a MAC,
`crypto::errc::authentication`: such a file is read by `crypto::pkcs12::parse` with `allow_no_mac` and given to (2));
`crypto::errc::malformed` for a file without a key or a certificate, a key of a kind TLS does not sign with, a key
that is not the leaf's (an RSA key whose signature does not verify under its own public key among them); (2) over a file without a MAC, read with `allow_no_mac`, in which anything was decrypted (a
shrouded key bag, a shrouded secret bag, an EncryptedData part, which mostly holds the certificates), these two are
`crypto::errc::authentication` with parse's own words for every failure after a decryption, "sgcl::crypto::pkcs12: the
content does not decrypt (a wrong password?)" (see Notes); (2) `crypto::errc::closed` for a file
[closed](../../../crypto/pkcs12/close.md) before the call, or (2) called from a destructor the collector runs while
the file's state dies in the same sweep, "sgcl::crypto::pkcs12: the file is closed", answered before anything else of
the file is read: a closed file without a key or a certificate answers it too.

## Complexity

Linear in the size of the file, besides its derivations, and one signature by the key verified under the leaf's
public key.

## Exceptions

None.

## Notes

Nothing authenticates a file without a MAC, read with `allow_no_mac`: what it encrypted (the key in a shrouded key
bag, the certificates in an EncryptedData part, a shrouded secret bag) is decrypted with nothing to check the bytes,
and a ciphertext altered so that its padding and its DER still read gives a key or a leaf certificate that is not the
one written. The match reads both the key and the leaf's public key, so an answer that told a refusal from a padding
that does not read would be a padding oracle on either: (2) answers every refusal of the key of a file in which
anything was decrypted as [parse](../../../crypto/pkcs12/parse.md) answers its own failures after a decryption, the
same code and words. The cost: under the right password, another certificate's key in such a file reads as a wrong
password, whether the key or the certificates were encrypted; the same file with its MAC, read by (1) or by `parse`
with the default options, names it ("the private key is not the leaf certificate's", `crypto::errc::malformed`). Only
a file in which nothing was decrypted (its key and its certificates both stored unencrypted) keeps that specific
answer without a MAC, and a file that has a MAC, read with `allow_no_mac`, has its MAC checked and answers as under
the default options. A key of a kind TLS does not sign with does not reach (2): `crypto::pkcs12` reads the same kinds
as TLS and refuses another itself, with the same words for a key a file without a MAC encrypted. A closed file and a
file without a key or a certificate keep their own answers.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/tls.h>

using namespace sgcl;

int main() {
    // a .p12 of the test certificate, made here (a server reads its own from a file)
    auto pem =
        crypto::x509::certificate::from_pem(io::read_text("tests/net/tls_testdata/ecdsa.pem"));
    auto key = crypto::p256::private_key::from_pem(
        crypto::read_secret("tests/net/tls_testdata/ecdsa.key"));
    crypto::x509::chain chain;
    chain.push_back(*pem);
    auto p12 = crypto::pkcs12::encode(*key, chain, crypto::secret_text("changeit").as_span());

    auto id = net::tls::identity::from_pkcs12(p12, crypto::secret_text("changeit").as_span());
    println("{} certificate(s)", id->certificates().size());
    auto wrong = net::tls::identity::from_pkcs12(p12, crypto::secret_text("nope").as_span());
    println("{}", wrong.error().message());
}
```

Output:

```text
1 certificate(s)
identity sgcl::crypto::pkcs12: the MAC does not verify (a wrong password?): message authentication failed
```

## See also

- [from_pem](from_pem.md): the same of PEM
- [crypto::pkcs12](../../../crypto/pkcs12/README.md)
- [sgcl::net::tls::identity](README.md)
