[sgcl](../../README.md) › [crypto](../README.md)

# sgcl::crypto::pkcs12

```cpp
#include <sgcl/crypto/pkcs12.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    class pkcs12 {
    public:
        struct options;
        struct secret_entry;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::pkcs12` is a PKCS #12 file read (RFC 7292): a private key, its certificate chain and their name in one
file sealed by a password — a `.p12` or `.pfx`, what browsers, Windows, macOS, Java's key stores and `openssl pkcs12`
exchange — and Java's stores of secret keys (AES and HMAC keys of a `KeyStore`). [parse](parse.md) reads one under its
password; [encode](encode.md) writes one as OpenSSL 3 writes it, [encode_secrets](encode_secrets.md) a store of secret
keys as Java's keytool writes it. The file's key is the module's, of whichever kind: [signing_key](signing_key.md) gives
it to whatever signs, [key_pkcs8](key_pkcs8.md) to the typed key, and
[net::tls::identity](../../net/tls/identity/README.md) takes the file whole,
`net::tls::identity::from_pkcs12(bytes, password)`. Go's standard library has no PKCS #12; this is what
`golang.org/x/crypto/pkcs12` (which reads only the legacy algorithms) and `go-pkcs12` give a Go program.

## Rules

- **A handle of one word**, read once and never changed; the key and the secrets lie in plain memory of their own,
  shared by copies.
- **[close](close.md) ends the file's work.** It zeroes and frees the key and the secrets at once, or, when a use runs
  on another thread, that use does it as it ends; it never waits. It closes the file for every copy of the handle and
  every [signing_key](signing_key.md) made from it, and a second call does nothing. After it
  [signing_key](signing_key.md), [key_pkcs8](key_pkcs8.md) and [secret](secret.md) throw `std::logic_error`; what is
  no secret stays: the certificates, the friendly name, [key_kind](key_kind.md), the secrets' names and algorithms.
  Without `close()` they are zeroed when the collector takes the state after the last copy and the last
  `signing_key` go, which may be long after their last use.
- **The file's key holds the file.** [signing_key](signing_key.md) holds the file's state, so it stays valid however
  long it is kept, and each of its uses is a use of the file's key: after [close](close.md) a signing function answers
  [errc::closed](../errc.md), [encode](encode.md), which has no error to answer with, throws `std::logic_error`, and a
  signature begun before the close ends with the key it began with.
- **Secrets**: the password is read where it lies, and its units for the derivations (a BMPString, RFC 7292 §B.1) are
  counted in one pass over it and written in a second straight into a buffer of their size, zeroed when let go of, with
  nothing between; a part is decrypted into plain memory and the key and the secrets copied from there into the handle's
  plain memory, never through memory nobody zeroes: every buffer the parse reads them through — the copy of a file given
  as a `span`, the definite form of a part in BER (a string in pieces, an indefinite length), a decrypted part copied
  for the reading — is zeroed by the time the parse returns, on success and on every error, and nothing of the result
  points into one. A file read where it lies ([parse](parse.md) (3–6)) is the caller's: a key it holds in the clear
  stays in the caller's bytes. The MAC is compared in constant time, the CBC padding checked in constant time, DES's and
  RC2's tables looked up in constant time.
- **What is read**: every password-based encryption of the files in use, as [pkcs8](../pkcs8.md) reads them — PBES2
  (PBKDF2 with HMAC-SHA-1 to SHA-512 or scrypt; AES-128/192/256-CBC, DES-EDE3-CBC, DES-CBC, RC2-CBC), PBES1 and the
  legacy PBEs of PKCS #12 (two- and three-key 3DES, RC2-128, RC2-40: what Windows, OpenSSL 1.x, OpenSSL 3's `-legacy`
  and Java before 8u301 write); the MAC of RFC 7292 (HMAC of SHA-1 to SHA-512) and PBMAC1 (RFC 9579); unencrypted
  parts; SafeContents nested up to 8 deep; a shrouded key's PrivateKeyInfo in DER or in BER, as OpenSSL reads it;
  secret bags (Java's, and others kept with their type); files without a MAC when asked (`options::allow_no_mac`). An
  empty password is tried as RFC 7292 has it (the BMPString's two zero bytes) and as OpenSSL writes `-passout pass:`
  (no bytes), the form whose MAC verifies used for the parts.
- **What is written**: OpenSSL 3's defaults (PBKDF2-HMAC-SHA-256 of 2048 iterations, AES-256-CBC, an HMAC-SHA-256
  MAC), and stores of secret keys as Java writes them; never a legacy PBE.
- **Not here**: RC4 and an MD5 MAC (refused, named; `openssl pkcs12` converts such a file), the public-key integrity
  and privacy modes, SDSI certificates, CRL bags (passed over).
- **A file without a MAC is refused** (`errc::authentication`), as Go's `x/crypto/pkcs12` refuses it: nothing binds
  its parts to the password, so whoever can change the file can put certificates and a key of their own in it.
  OpenSSL reads one; `options::allow_no_mac` does too.
- **Errors** ([parse](parse.md)): a wrong password is `errc::authentication`; what the module does not have
  `errc::unsupported`, named; bytes that do not read `errc::malformed`, and so is a shrouded key bag that decrypts to
  bytes that are not one SEQUENCE under a MAC that verified the password. In a file without a MAC every failure after a
  decryption (a shrouded key bag, Java's shrouded secret bag, an EncryptedData part; a key of a kind the module does not
  have among them) is `errc::authentication` with a wrong password's message: nothing else checks the password, and a
  second answer would tell whoever alters the file whether a padding read. A derivation of more iterations than
  `options::max_iterations` (a million), or one that would take all of a file's past `options::max_total_iterations`
  (four million: the MAC and every encrypted part together), is refused before it runs.

## How it works

Each use of the key or the secrets — a signature through a [signing_key](signing_key.md), [key_pkcs8](key_pkcs8.md),
[secret](secret.md) — adds to its own work two atomic operations on one of 16 counters, the one its thread was given,
and no allocation and no lock. Its own work is apart: [key_pkcs8](key_pkcs8.md) and [secret](secret.md) return a copy, a
[secret_bytes](../secret_bytes/README.md) that holds up to 64 bytes in itself and more in a block of plain memory of its
own, and a signature allocates its result. [close](close.md) takes no lock and waits for no use: one atomic store and a
look at the counters, and the last use to end zeroes what the close could not. The end mark and the counters take 2176
bytes of the file's state on arm64 (1088 on x86-64, computed, not yet measured), whatever the size of the file.

## Member types

| Type | Definition |
|---|---|
| [options](../pkcs12-options.md) | the friendly name and iterations of a file written; the most iterations of one read, and whether one without a MAC is |
| [secret_entry](../pkcs12-secret_entry.md) | a secret key of a store written: its alias, its algorithm's OID, its bytes |

## Member functions

| Function | Description |
|---|---|
| [parse](parse.md) | a file read under its password (static) |
| [encode](encode.md) | a file of a key and its chain (static) |
| [encode_secrets](encode_secrets.md) | a store of secret keys, as Java's keytool writes one (static) |

#### Observers

| Function | Description |
|---|---|
| [certificates](certificates.md) | the chain, the leaf first |
| [friendly_name](friendly_name.md) | the name of the key or the leaf |
| [key_kind](key_kind.md) | the kind of the key |
| [signing_key](signing_key.md) | the key as the module signs with it |
| [key_pkcs8](key_pkcs8.md) | the key's PKCS #8, in plain memory |
| [secret_count](secret_count.md) | the number of secret bags |
| [secret_name](secret_name.md) | a secret's friendlyName (Java's alias) |
| [secret_algorithm](secret_algorithm.md) | the OID of a secret's algorithm |
| [secret](secret.md) | a secret's bytes, by its place or its name, in plain memory |

#### Closing

| Function | Description |
|---|---|
| [close](close.md) | the end of the file's work: its key and secrets zeroed, for every copy and every signing_key |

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

    // read back: the same key and the chain
    auto read = crypto::pkcs12::parse(file, crypto::secret_text("password").as_span()).value();
    println("{} {} certificate(s)", read.friendly_name(), read.certificates().size());
    auto typed = crypto::p256::private_key::from_pkcs8_der(read.key_pkcs8());
    println("{}", typed->public_key() == key.public_key());
}
```

Output:

```text
example 1 certificate(s)
true
```

## See also

- [x509::signing_key](../x509-signing_key/README.md), [x509::certificate](../x509-certificate/README.md)
- [net::tls::identity::from_pkcs12](../../net/tls/identity/from_pkcs12.md)
- [secret_bytes](../secret_bytes/README.md), [read_secret](../read_secret.md)
- [sgcl::crypto](../README.md)
