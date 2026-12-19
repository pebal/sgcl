[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [private_key](README.md)

# sgcl::net::ssh::private_key::to_openssh

```cpp
crypto::secret_text to_openssh(string_view passphrase = {}) const;
```

The key in OpenSSH's file format, as ssh-keygen writes it: `-----BEGIN OPENSSH PRIVATE KEY-----`, the base64 in lines of
70 characters, the comment kept; unencrypted, or with a passphrase encrypted under bcrypt_pbkdf (16 rounds, a 16-byte
salt) and aes256-ctr, ssh-keygen's default. A [crypto::secret_text](../../../crypto/secret_text/README.md), the form
of a secret that is text: never managed memory, zeroed when it goes; its bytes through `as_span()`, its text through
`as_string_view()`. The passphrase is used within the call by bcrypt_pbkdf and kept by nothing; the key and IV it
derives lie in a `crypto::secret_bytes` of the call, zeroed when it returns.

## How it works

The key's fields are written into buffers of the call, plain memory, each reserved once from the key's size (its
public part's, five times for RSA, and 96 bytes), so that they are written without a growth; a growth would copy into
a new block and zero the one it leaves. The section in the clear is encrypted in place, the whole file base64-encoded
and copied into the `crypto::secret_text` returned (the copy's storage taken over, not copied again), and every buffer
of the call is zeroed when the call returns. The file is never in managed memory. The base64 is computed by
arithmetic on each byte, with no table indexed by it, so the time of the encoding and the cache lines it touches
depend on the length of the key alone, not on its bytes.

## Parameters

| Parameter | Description |
|---|---|
| `passphrase` | the passphrase to encrypt with, read where it lies: a literal, a `std::string`, a [crypto::secret_text](../../../crypto/secret_text/README.md)'s `as_string_view()`; empty: unencrypted |

## Return value

The file's text.

## Complexity

Linear in the key; with a passphrase, bcrypt_pbkdf's 16 rounds.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed), and after [close](close.md).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    net::ssh::private_key key = net::ssh::private_key::generate();
    crypto::secret_text text = key.to_openssh("passphrase");
    net::ssh::private_key back = net::ssh::private_key::parse(text.as_span(), "passphrase");
    println("{}", back.public_key() == key.public_key());
}
```

Output:

```text
true
```

## See also

- [save](save.md), [parse](parse.md)
- [sgcl::net::ssh::private_key](README.md)
