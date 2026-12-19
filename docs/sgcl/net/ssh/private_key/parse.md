[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [private_key](README.md)

# sgcl::net::ssh::private_key::parse

```cpp
static expected<private_key, io::error> parse(span<const byte> text,
                                              string_view passphrase = {}) noexcept;
```

A key from a key file's text: OpenSSH's format when its BEGIN line is there (encrypted with the passphrase when it
is: bcrypt_pbkdf with aes256-ctr, aes192-ctr, aes128-ctr, aes256-gcm or aes128-gcm), PEM's otherwise (`PRIVATE KEY`
of PKCS #8, `EC PRIVATE KEY` of SEC 1, `RSA PRIVATE KEY` of PKCS #1, unencrypted). The text is read where it lies,
during the call, and nothing of it is kept but what the key is parsed into: a `crypto::secret_bytes` of
[crypto::read_secret](../../../crypto/read_secret.md), a buffer of the program's, a text through its `as_span()` (a
`string`'s bytes are managed: the program's choice). An OpenSSH key's comment is kept. The passphrase is used within
the call by bcrypt_pbkdf and kept by nothing; the key and IV it derives lie in a `crypto::secret_bytes` of the call,
zeroed when it returns, on a refusal too. The base64 of an OpenSSH file is decoded by arithmetic on each character,
with no table indexed by it, into buffers of the call zeroed when it returns, so its time and the cache lines it
touches depend on the length of the text alone; it is read as strictly as
[encoding::base64::standard](../../../encoding/base64/README.md) reads it, line breaks aside.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the key file's text |
| `passphrase` | the passphrase of an encrypted key, read where it lies: a literal, a `std::string`, a [crypto::secret_text](../../../crypto/secret_text/README.md)'s `as_string_view()`; empty: none |

## Return value

The key. Or the [io::error](../../../io/error/README.md), op `ssh key`, of crypto's codes:

- `malformed` for a text that is no key of these forms (an encrypted key of 0 bcrypt_pbkdf rounds among them); for
  a key whose check words do not agree in a file that is not encrypted; and for a key whose padding or public half
  does not agree in a file that is not encrypted or behind an AES-GCM tag that verified;
- `unsupported` for a cipher, a KDF or a key type not read here; and,
  `bcrypt_pbkdf of <n> rounds, more than the 1024 read here`, for an encrypted key whose file names more than 1024
  rounds, under any passphrase given and before a round is derived (with none, `authentication`, as for every
  encrypted key). A file from outside names its own work, and the bound keeps one file from costing minutes of a
  core. It stops fitting for a program that must read a key of more rounds, which none met in practice has (16, 24,
  64 and 100 are the values guides give); reading one would take a form with a bound of its own;
- `authentication`, "encrypted: no passphrase, or a wrong one", for an encrypted key with no passphrase or a wrong
  one, for check words that do not agree in any encrypted file, and under AES-CTR for every refusal after the decryption too: a key that does not read, its padding, a public
  half that differs from the file's.

## Complexity

Linear in the text; an encrypted key's bcrypt_pbkdf takes the rounds its file names, up to 6.75 ms each on an Apple
arm64 core (half that under aes128): 24, what ssh-keygen of OpenSSH 10.2 writes, about 0.16 s; 16, what older
ssh-keygen and [to_openssh](to_openssh.md) write, about 0.1 s; 1024, the most read, about 6.9 s.

## Exceptions

None.

## Notes

AES-CTR has no tag: past the check words, which a wrong passphrase passes by chance once in 2^32, nothing
authenticates the plaintext, and a file altered behind them decrypts to a key that does not read. An answer that
told such a file from a wrong passphrase would tell its alterer something of the plaintext, so under AES-CTR both
are the one answer of a wrong passphrase. The cost: a file damaged inside its encrypted part reads, under the right
passphrase, as a wrong one. Under AES-GCM the tag verifies the passphrase and the encrypted section (the outer public key lies outside
it), and what is refused
behind it is named.

Under AES-CTR the one answer still leaves the time: check words that differ return before the key's reader runs,
while check words that agree run the reader, the check of the padding and the comparison with the outer public key,
work far below the derivation before it (bcrypt_pbkdf's rounds, about a tenth of a second at ssh-keygen's 16); this
is accepted while each query costs the file's derivation and the work after the check words stays small beside it,
and it stops holding for a program that lets an outsider submit altered files and time many answers, or for a cheap
derivation (a low count of rounds): a time that did not tell them apart would cost every successful decryption
constant work after it, and such a program limits the rate of its attempts or pads the time of the answer itself.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    crypto::secret_bytes text = crypto::read_secret("tests/net/ssh/testdata/p256");
    net::ssh::private_key key = net::ssh::private_key::parse(text);
    println("{} {}", key.public_key().type_name(), key.comment());
    auto broken =
        net::ssh::private_key::parse(string("-----BEGIN OPENSSH PRIVATE KEY-----\n").as_span());
    println("{}", broken.error().code() == crypto::errc::malformed);
}
```

Output:

```text
ecdsa-sha2-nistp256 test-p256
true
```

## See also

- [load](load.md)
- [to_openssh](to_openssh.md)
- [sgcl::net::ssh::private_key](README.md)
