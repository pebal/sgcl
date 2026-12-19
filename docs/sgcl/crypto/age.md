[sgcl](../README.md) › [crypto](README.md)

# sgcl::crypto::age

```cpp
#include <sgcl/crypto/age.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::age {
    class recipient;
    class identity;
    struct options;
    class writer;
    class reader;

    vector<byte> encrypt(span<const byte> plaintext, const recipient& to, const options& o = {});
    vector<byte> encrypt(span<const byte> plaintext, const vector<recipient>& to,
                         const options& o = {});
    vector<byte> encrypt_with_passphrase(span<const byte> plaintext, span<const byte> passphrase,
                                         const options& o = {});
    expected<vector<byte>, error> decrypt(span<const byte> file, const identity& id);
    expected<vector<byte>, error> decrypt_with_passphrase(span<const byte> file,
                                                          span<const byte> passphrase,
                                                          int max_work_factor = 18);
}
```

`sgcl::crypto::age` is the file encryption of [age-encryption.org/v1](https://c2sp.org/age), the format of the `age`
and `rage` tools, of sops and chezmoi: a file encrypted to [recipients](age-recipient/README.md) — X25519 keys
(`age1…`), SSH keys (ssh-ed25519, ssh-rsa) — or under a passphrase (scrypt), and decrypted with the matching
[identity](age-identity/README.md). A random file key of 16 bytes is wrapped to each recipient in a stanza of the
header, the header is closed by an HMAC under a key of the file key, and the payload is STREAM: chunks of 64 KiB of
ChaCha20-Poly1305, each chunk's nonce its number and whether it is the last, so that no chunk can be dropped, moved,
added or cut off unnoticed. Go has age outside its standard library (filippo.io/age); here it is in the module.

Data in memory goes through [encrypt](age-encrypt.md) and [decrypt](age-decrypt.md), with the ASCII armor
(`-----BEGIN AGE ENCRYPTED FILE-----`) for text channels; a file of any size through the streams,
[writer](age-writer/README.md) and [reader](age-reader/README.md), over any `io::writer` and `io::reader`, in a
few chunks of 64 KiB of memory whatever the file's size. The two are handles of one word, as io's streams are: a copy
is the same stream, and a default-constructed one holds none. Each has a close, which lets go of its keys at once: a
stream left before its end
and not closed keeps them until the sweep.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **Written from the specification.** No age tool and no test kit of the format were on the machine it was written
  on: the tests hold the format to the specification as written and to its own round trips; its interoperability with
  age itself is to be checked.
- **Recipients and identities**: a recipient is a public value, copied and kept in a vector; an identity is a secret,
  move-only, zeroed when it goes. A passphrase is neither: [encrypt_with_passphrase](age-encrypt_with_passphrase.md)
  makes a file with one scrypt stanza and nothing else, as the specification asks.
- **What decrypts is authentic.** A tag that does not match, a header whose MAC does not, a file cut short or
  extended is [errc::authentication](errc.md); a header that cannot be read [errc::malformed](errc.md). The stream
  hands out a chunk's plaintext only after its tag is checked: what came out before an error was the sender's.
- **Its own copies of the plaintext are zeroed** wherever it lets them go: the writer's buffer of the chunk it
  gathers, the reader's buffer of the chunk it opens (at the end, a failure, close, the sweep and a growth), and the
  result of a decrypt a chunk fails half-way. What it takes from the program and what it hands out stay the
  program's, a plaintext not being a secret ([the rules of crypto](README.md#the-rules)): it zeroes none of them.
- **A header is at most a mebibyte** (1 MiB, through the newline of its MAC line), in memory as in a stream: one of
  more is [errc::malformed](errc.md) before any of its stanzas is unwrapped, so that a file of a million stanzas
  cannot cost a scalar multiplication each, and none is written ([encrypt](age-encrypt.md) and the
  [writer](age-writer/README.md) refuse so many recipients, `invalid_argument`). A stanza is about a hundred bytes an
  X25519 recipient, a few hundred an ssh-rsa one.
- **SSH keys**: a recipient reads the OpenSSH public-key line itself; an SSH private key comes as the module's own
  key, [ed25519::private_key](ed25519-private_key/README.md) or [rsa::private_key](rsa-private_key/README.md), read
  from the key file by [net::ssh](../net/ssh/README.md) or from PKCS #8.
- **The work factor** of a passphrase is scrypt's N = 2^work_factor: 18 by default (256 MiB, about 0.7 s), what the
  writer makes and the most a file is let ask: one asking more is [errc::unsupported](errc.md), the error naming
  `max_work_factor`, before any work. A header of about 200 bytes could otherwise commit 4 GiB and seconds of a core
  (22, the maximum Go's age takes by default, which it calls unsuited to files from outside). A program raises the
  maximum for files it trusts.

## Member types

| Type | Definition |
|---|---|
| [age::identity](age-identity/README.md) | who decrypts: an X25519 identity or an SSH private key |
| [age::options](age-options.md) | the armor and the passphrase's work factor of a file made |
| [age::reader](age-reader/README.md) | a stream that decrypts an age file as it is read |
| [age::recipient](age-recipient/README.md) | whom a file is encrypted to: an X25519 key or an SSH public key |
| [age::recipient::kind](age-recipient-kind.md) | the kind of a recipient's or an identity's key |
| [age::writer](age-writer/README.md) | a stream that encrypts what is written to it into an age file |

## Non-member functions

| Function | Description |
|---|---|
| [age::decrypt](age-decrypt.md) | the plaintext of a file, binary or armored, for an identity |
| [age::decrypt_with_passphrase](age-decrypt_with_passphrase.md) | the plaintext of a file encrypted under a passphrase |
| [age::encrypt](age-encrypt.md) | data encrypted to one recipient or several |
| [age::encrypt_with_passphrase](age-encrypt_with_passphrase.md) | data encrypted under a passphrase (scrypt) |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto id = crypto::age::identity::generate();
    println("{}", id.to_recipient().to_string().starts_with("age1"));

    vector<byte> file = crypto::age::encrypt(string("meet at noon").as_span(), id.to_recipient());
    println("{} bytes", file.size());
    auto plain = crypto::age::decrypt(file, id);
    println("{}", string(plain.value()));

    file[file.size() - 1] ^= byte(1);   // the last byte of the tag
    println("{}", crypto::age::decrypt(file, id).error().message());
}
```

Output:

```text
true
212 bytes
meet at noon
age: a payload chunk does not authenticate (damaged, truncated, or not the last)
```

## See also

- [x25519](x25519.md), [ed25519](ed25519.md), [rsa](rsa.md): the keys of its recipients
- [chacha20_poly1305](chacha20_poly1305/README.md), [scrypt](scrypt/README.md): what it is built of
- [hpke](hpke.md): a message sealed to a public key, without a file format
- [The module](README.md)
