[sgcl](../../README.md) › [crypto](../README.md) › [pkcs12](README.md)

# sgcl::crypto::pkcs12::parse

```cpp
static expected<pkcs12, error> parse(span<const byte> file, span<const byte> password) noexcept;    // (1)
static expected<pkcs12, error> parse(span<const byte> file, span<const byte> password,              // (2)
                                     const options& o) noexcept;
static expected<pkcs12, error> parse(const req::declares<family::bytes> auto& file,                 // (3)
                                     span<const byte> password) noexcept;
static expected<pkcs12, error> parse(const req::declares<family::bytes> auto& file,                 // (4)
                                     span<const byte> password, const options& o) noexcept;
template<class B, class E> requires req::declares<B, family::bytes>
static expected<pkcs12, error> parse(const expected<B, E>& file, span<const byte> password);        // (5)
template<class B, class E> requires req::declares<B, family::bytes>
static expected<pkcs12, error> parse(const expected<B, E>& file,                                    // (6)
                                     span<const byte> password, const options& o);
```

The contents of a PKCS #12 file (DER, or the BER of older writers) under its password: the MAC checked first, over
the whole of what it covers, then every part decrypted and read. A file without a MAC is refused unless
`options::allow_no_mac` asks for it: nothing in it binds its parts to the password, and a part that is not encrypted
(a certificate, even a key) reads under any password. The password is the bytes given, read where they lie
(a [secret_bytes](../secret_bytes/README.md) of [read_secret](../read_secret.md), a
[secret_text](../secret_text/README.md)'s `as_span()`); the MAC of RFC 7292 takes
it as UTF-16 (a password that is not UTF-8 byte by byte, as OpenSSL takes it), and so do the legacy PBEs; PBES2 as
it is. An empty password is tried as RFC 7292 has it (two zero bytes) and as OpenSSL writes `-passout pass:` (no
bytes), the form whose MAC verifies used for the parts. What is read: every encryption [pkcs8](../pkcs8.md) reads —
PBES2 with PBKDF2 (HMAC-SHA-1 to SHA-512) or scrypt and AES-128/192/256-CBC, DES-EDE3-CBC, DES-CBC or RC2-CBC, PBES1,
the legacy PBEs of PKCS #12 (two- and three-key 3DES, RC2-128, RC2-40) — the MAC of RFC 7292 (HMAC of SHA-1 to
SHA-512) and PBMAC1 (RFC 9579), parts not encrypted, SafeContents nested up to 8 deep, a file without a MAC when
asked; keys of the kinds the module has, a shrouded key's PrivateKeyInfo in DER or in BER (as OpenSSL reads it),
certificates, secret bags, their friendlyName and localKeyId. The leaf is
the key's certificate by its localKeyId, else by its public key; the chain follows it, each certificate's issuer
after it.

- (1–2) The file as a `span` of bytes (a `std::vector<byte>`, a buffer of the program's, a
  [secret_bytes](../secret_bytes/README.md)): copied once, at the call, since what the parse reads are views of the
  bytes, into a buffer of its length that the parse zeroes when it returns.
- (3–4) The file as an object of the [bytes](../../core/family/bytes.md) family, which keeps its bytes with their
  owner (a `vector<byte>`, a `string`, a `slice<const byte>`): read where it lies, no copy. The bytes stay the
  caller's, and so does a key the file holds in the clear (a key bag of `openssl pkcs12 -keypbe NONE`): zeroing it is
  the caller's.
- (5–6) An [expected](../../core/expected/README.md) of such an object, passed whole
  (`parse(io::read_file(p), password)`), taken as its value: read as the object of (3–4) is, with no `*` at the
  call; without a value, `bad_expected_access<E>` with the error's message.

## How it works

The file is read as BER, and what is read are views of its bytes. A part that is not in its definite form (a string
in pieces, an indefinite length, at the PFX, the AuthenticatedSafe or a part's SafeContents) is first written out in
that form, into a buffer of its size, and read from there. The MAC is checked over the AuthenticatedSafe before any
part is decrypted; an encrypted part is decrypted into plain memory and, where the reading needs views of it, copied
once into a buffer of its size; a shrouded key that decrypts in BER is written out in its definite form, into a
buffer of plain memory of about its size, and read from there. The key and the secrets are copied into the handle's
plain memory, the certificates, the names and the ids into objects of their own: nothing of the result points into
the file or into a buffer of the parse, and the file may be dropped as soon as the call returns.

Every buffer of the parse that may have held the key or a secret — the copy of (1–2), each definite form (a
shrouded key's among them), each decrypted part and its copy — is zeroed by the time the parse returns, on success
and on every error. Each is at most about the size of the file, and its zeroing is one pass over it: linear in the
file, small beside the derivations, which take almost all the time of an encrypted file. A file in DER given as (3–6)
is read with no copy of its bytes.

The zeroing ends where the caller's bytes begin: (3–6) leave the file, and a key bag in the clear in it, where it
lies. A program that reads such a file keeps it in a [secret_bytes](../secret_bytes/README.md) and calls (1–2), whose
copy the parse zeroes, or in memory it zeroes itself.

## Parameters

| Parameter | Description |
|---|---|
| `file` | the file's bytes |
| `password` | the password's bytes: a `secret_bytes`, or a `secret_text` through `as_span()` |
| `o` | (2, 4, 6) `max_iterations`, `max_total_iterations`, `allow_no_mac` ([options](../pkcs12-options.md)) |

## Return value

The file read, or an error:

- `errc::authentication`: a MAC that does not verify, a part whose padding does not read — a wrong password; a file
  without a MAC, unless `allow_no_mac`. In a file without a MAC, every failure after a decryption, with the same
  message as a padding that does not read ("the content does not decrypt (a wrong password?)"): a shrouded key bag
  that decrypts to bytes that are not one SEQUENCE (in DER or BER) or to a key of a kind the module does not have,
  Java's shrouded secret bag whose key does not read, an EncryptedData part whose SafeContents or bags do not read.
  About one wrong password in 256 passes the padding by chance, nothing but the MAC checks the password, and a second
  answer would tell whoever alters the file whether a padding read; so without a MAC a key of another kind under the
  right password reads as a wrong password too, as does another certificate's key in
  [net::tls::identity::from_pkcs12](../../net/tls/identity/from_pkcs12.md) whenever anything of the file was
  decrypted;
- `errc::unsupported`: RC4 or an MD5 MAC, a public-key integrity mode, a key of a kind the module does not have (in a
  file whose MAC verified, or in a part not encrypted), SafeContents nested deeper than 8, a derivation of more than
  `max_iterations`, or one that would take the file's iterations past `max_total_iterations`, named in the message;
- `errc::malformed`: bytes that do not read, those a decryption gives among them in a file whose MAC verified: a
  shrouded key bag that decrypts to bytes that are not one SEQUENCE ("a shrouded key bag decrypts, but to bytes that
  are not a PrivateKeyInfo"; a SEQUENCE that is not a key goes on to the key's reader, `errc::unsupported`).

## Complexity

Linear in the size of the file, besides the derivations: three of the file's iterations each (2048 by OpenSSL's
default), never more iterations in all than `max_total_iterations`.

## Exceptions

- (1–4) None.
- (5–6) `bad_expected_access<E>` with the error's message when `file` holds no value.

## Notes

In a file without a MAC the time of a refusal is not the same for every padding: the parse returns as soon as a
part's padding does not read, while a padding that reads goes on to what the part holds (a shrouded key's reader, an
EncryptedData part's bags and the decryptions nested in them); this is accepted while each query costs the file's
derivation and the work after the padding stays small beside it, and it stops holding for a program that lets an
outsider submit altered files without a MAC and time many answers, or for a cheap derivation (a low count): evening
the time out would cost every successful decryption constant work after it, and such a program limits the rate of its
attempts or pads the time of the answer itself (a file with a MAC has its password checked before any decryption).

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
    println("{} certificate(s), {}", read->certificates().size(), read->friendly_name());
    auto wrong = crypto::pkcs12::parse(file, crypto::secret_text("Password").as_span());
    println("{}", wrong.error().message());
}
```

Output:

```text
1 certificate(s), example
sgcl::crypto::pkcs12: the MAC does not verify (a wrong password?)
```

## See also

- [encode](encode.md)
- [net::tls::identity::from_pkcs12](../../net/tls/identity/from_pkcs12.md)
- [sgcl::crypto::pkcs12](README.md)
