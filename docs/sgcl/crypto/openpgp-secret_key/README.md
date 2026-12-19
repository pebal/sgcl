[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md)

# sgcl::crypto::openpgp::secret_key

```cpp
#include <sgcl/crypto/openpgp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::openpgp {
    class secret_key;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::openpgp::secret_key` is an OpenPGP secret key, a transferable secret key (RFC 9580 §10.2): the
certificate and the secret parts of its keys. A key made here by [generate](generate.md) is v6 — Ed25519 that
certifies and signs and an X25519 subkey that decrypts, or Ed448 and X448 — and one read by [parse](parse.md) may be
v4, to decrypt the messages made to it and sign nothing. It [signs](../openpgp-sign.md) and
[decrypts](../openpgp-decrypt.md); its [public_certificate](public_certificate.md) is what others are given, and
[to_armor](to_armor.md) writes it, under a passphrase (a `string`, ciphertext) or not (a
[secret_text](../secret_text/README.md), never in managed memory).

## Rules

- **A secret, so no copy.** Move-only: a second one is [clone](clone.md), with secrets of its own. A move copies the
  handle's one word, so a key moved from still names the same key. The secret parts are
  [secret_bytes](../secret_bytes/README.md), zeroed when they are let go of ([How it works](#how-it-works) says where they lie).
- **[close](close.md) ends the key's work.** It zeroes and frees the secret parts at once, or, when a use runs on
  another thread, that use does it as it ends; it never waits. It closes the key for every handle of it, a key moved
  from among them, and a second call does nothing. After it [public_certificate](public_certificate.md),
  [to_armor](to_armor.md), [clone](clone.md) and [sign](../openpgp-sign.md) throw `std::logic_error`,
  [encrypt](../openpgp-encrypt.md) with it as the signer and [decrypt](../openpgp-decrypt.md) with it among the keys
  answer [errc::closed](../errc.md), and [decrypt_stream](../openpgp-decrypt_stream.md) answers `io::errc::closed`.
  Without `close()` the secrets are zeroed when the collector takes the key's state, which may be long after their
  last use.
- **Protected keys** are opened by [parse](parse.md) with their passphrase, within the [limits](../openpgp-limits.md)
  of Argon2 and iterated hashing; [to_armor](to_armor.md) with a passphrase protects every secret by Argon2 (3 passes,
  4 lanes, 64 MiB) and AES-256-OCB (S2K usage 253).
- **What signs**: a v6 Ed25519 or Ed448 key, not revoked, valid now; a v4 key signs nothing here, as nothing v4 is
  written (`invalid_argument`).

## How it works

A secret key keeps its certificate as a [certificate](../openpgp-certificate/README.md#how-it-works) does, its keys'
bodies, signature packets, user IDs and subkeys in managed memory, each once, counted by the collector's trigger. Its
keys' secret parts are [secret_bytes](../secret_bytes/README.md) in the key's state: a part of up to 64 bytes — the
native keys' 32 to 57 bytes, an ECDH scalar — lies inline in the state, which is managed memory, and a longer one, an
RSA key's, in plain memory of its own; each is zeroed by [close](close.md) or when the collector takes the state. An
Ed25519 key with an X25519 subkey keeps no plain memory.

What keeps [close](close.md) apart from the uses of the secrets costs the key 2176 bytes of its state on arm64 (1088
on x86-64, computed, not yet measured): an end mark and 16 counters, each on a cache line of its own. A use allocates
nothing and takes no lock: two atomic operations on its thread's counter and a read of the end mark. `close()` takes
no lock and waits for no use: one atomic store and a look at the counters, the last use to end zeroing the secrets.
[decrypt](../openpgp-decrypt.md) and [decrypt_stream](../openpgp-decrypt_stream.md) hold the keys only until one has
given the session key; a stream then reads on without them.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](openpgp-secret_key.md) | takes another key over; one is made by the static functions |
| [operator=](operator_assign.md) | takes another key over |
| [clone](clone.md) | a second key of the same secrets |
| [generate](generate.md) | a new v6 key (static) |
| [parse](parse.md) | a secret key, armored or binary, opened with its passphrase (static) |

#### Observers

| Function | Description |
|---|---|
| [public_certificate](public_certificate.md) | the certificate, what others are given |

#### Conversions

| Function | Description |
|---|---|
| [to_armor](to_armor.md) | the key armored, `PRIVATE KEY BLOCK`, under a passphrase (a `string`) or not (a `secret_text`) |

#### Closing

| Function | Description |
|---|---|
| [close](close.md) | the end of the key's work: its secrets zeroed, for every handle |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    const crypto::secret_text passphrase = "correct horse battery staple";
    string saved = key.to_armor(passphrase.as_span());

    auto opened = crypto::openpgp::secret_key::parse(saved.as_span(), passphrase.as_span());
    auto fingerprint = key.public_certificate().fingerprint();
    println("{}", opened->public_certificate().fingerprint() == fingerprint);
    const crypto::secret_text wrong = "wrong";
    auto refused = crypto::openpgp::secret_key::parse(saved.as_span(), wrong.as_span());
    println("{}", refused.error().message());
}
```

Output:

```text
true
OpenPGP: the secret key does not open with this passphrase
```

## See also

- [certificate](../openpgp-certificate/README.md): the public part
- [key_options](../openpgp-key_options.md): what a key is made with
- [sgcl::crypto::openpgp](../openpgp.md)
