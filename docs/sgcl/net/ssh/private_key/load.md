[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [private_key](README.md)

# sgcl::net::ssh::private_key::load

```cpp
static expected<private_key, io::error> load(string_view path,
                                             string_view passphrase = {}) noexcept;
```

The key of a file, as [parse](parse.md) reads a text: the file's bytes read straight into a `crypto::secret_bytes`,
never into managed memory. What `ssh` reads from `~/.ssh/id_ed25519`.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the key file |
| `passphrase` | the passphrase of an encrypted key, read where it lies as [parse](parse.md) reads it; empty: none |

## Return value

The key. Or the [io::error](../../../io/error/README.md) of the file (`ENOENT` …), or [parse](parse.md)'s, its path
the file's: a file encrypted under AES-CTR answers every refusal after the decryption as a wrong passphrase, a file
damaged inside its encrypted part among them; a file of more than 1024 bcrypt_pbkdf rounds is `unsupported`,
`ssh key <path>: bcrypt_pbkdf of <n> rounds, more than the 1024 read here: unsupported algorithm or parameter`,
under any passphrase given and before a round is derived, the bound [parse](parse.md) states with its reason. A file whose
reads wait on the reactor (a device; on macOS a socket opened by its `/dev/fd/N`; elsewhere a FIFO) where the
reactor's thread cannot be made is the error of its read, op `read`, with the code of that refusal.

## Complexity

Linear in the file, as [parse](parse.md); an encrypted key's bcrypt_pbkdf as there: 24 rounds, what ssh-keygen writes,
about 0.16 s, and at most 1024 read, about 6.9 s.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    net::ssh::private_key key =
        net::ssh::private_key::load("tests/net/ssh/testdata/rsa_enc", "correct horse");
    println("{} {}", key.public_key().type_name(), key.comment());
    println("{}", net::ssh::private_key::load("no/such/key").error().is_not_found());
}
```

Output:

```text
ssh-rsa test-rsa-enc
true
```

## See also

- [parse](parse.md)
- [save](save.md)
- [sgcl::net::ssh::private_key](README.md)
