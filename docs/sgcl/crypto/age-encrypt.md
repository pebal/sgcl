[sgcl](../README.md) › [crypto](README.md) › [age](age.md)

# sgcl::crypto::age::encrypt

```cpp
vector<byte> encrypt(span<const byte> plaintext, const recipient& to, const options& o = {});    // (1)
vector<byte> encrypt(span<const byte> plaintext, const vector<recipient>& to,                    // (2)
                     const options& o = {});
```

1. `plaintext` encrypted to `to`: a random file key wrapped in the recipient's stanza, the header and its MAC, a random
   nonce and the payload in chunks of 64 KiB.
2. The same to every recipient of `to`, each a stanza of the header: any of their identities decrypts the file.

With `o.armor` the file is the ASCII armor, lines of base64 between `-----BEGIN AGE ENCRYPTED FILE-----` and
`-----END AGE ENCRYPTED FILE-----`, which [decrypt](age-decrypt.md) reads as it reads the binary file.

## Parameters

| Parameter | Description |
|---|---|
| `plaintext` | the data, bytes (a text through `as_span()`) |
| `to` | the recipient, or the recipients |
| `o` | the armor; `work_factor` is a passphrase's and plays no part |

## Return value

The file's bytes.

## Complexity

Linear in `plaintext.size()`; an ssh-rsa recipient costs an RSA encryption, the others an X25519 multiplication.

## Exceptions

`invalid_argument` when `to` is an empty vector, or holds so many recipients that the header would pass a mebibyte,
the most [decrypt](age-decrypt.md) reads (about ten thousand X25519 recipients).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto alice = crypto::age::identity::generate();
    auto bob = crypto::age::identity::generate();
    vector<crypto::age::recipient> both = {alice.to_recipient(), bob.to_recipient()};
    auto file = crypto::age::encrypt(string("for both of you").as_span(), both);
    println("{} {}", string(crypto::age::decrypt(file, alice).value()), string(crypto::age::decrypt(file, bob).value()));

    auto text =
        crypto::age::encrypt(string("armored").as_span(), alice.to_recipient(), {.armor = true});
    println("{}", string(text).starts_with("-----BEGIN AGE ENCRYPTED FILE-----"));
}
```

Output:

```text
for both of you for both of you
true
```

## See also

- [decrypt](age-decrypt.md): the other way
- [writer](age-writer/README.md): a stream of any size
- [encrypt_with_passphrase](age-encrypt_with_passphrase.md): under a passphrase
- [sgcl::crypto::age](age.md)
