[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [private_key](README.md)

# sgcl::net::ssh::private_key::from_key

```cpp
static private_key from_key(const req::declares<crypto::family::signer> auto& key,
                            string_view comment = {});
```

The SSH key of a private key the program holds, with the comment given. The key is a
[crypto::family::signer](../../../crypto/family/signer.md) of a kind SSH signs with here, a list the function closes:
[Ed25519](../../../crypto/ed25519-private_key/README.md) (`ssh-ed25519`), ECDSA on
[P-256](../../../crypto/p256-private_key/README.md), P-384 or P-521 (`ecdsa-sha2-nistp256` …), or
[RSA](../../../crypto/rsa-private_key/README.md) (`ssh-rsa`, signing `rsa-sha2-512`); a key of another kind, Ed448
ML-DSA or a signer of the program's own among them, does not compile. Nothing about the key can be refused, so the
result is the key itself, not an `expected`.

The key is cloned into the handle's own unmanaged block, never into managed memory, and zeroed by
[close](close.md); the program's key stays the program's. A key in a file is read by [parse](parse.md) or [load](load.md)
instead, which need no key object in between.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the private key, cloned |
| `comment` | the comment of the key's text forms, empty by default |

## Return value

The key.

## Complexity

Linear in the size of the key: a clone, and the public key's blob written once.

## Exceptions

`logic_error` when the key was moved from, as every operation on such a key.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

// A kind of key from_key takes
template<class K>
concept ssh_key = requires(const K& k) {
    net::ssh::private_key::from_key(k);
};

int main() {
    auto ec = crypto::p384::private_key::generate();
    net::ssh::private_key key = net::ssh::private_key::from_key(ec, "deploy@ci");
    println("{} {}", key.public_key().type_name(), key.comment());
    string data = "data";
    println("{}", key.public_key().verify(data.as_span(), key.sign(data.as_span())));
    println("{} {}", ssh_key<crypto::rsa::private_key>, ssh_key<crypto::ed448::private_key>);
}
```

Output:

```text
ecdsa-sha2-nistp384 deploy@ci
true
true false
```

## See also

- [generate](generate.md): a new key
- [parse](parse.md), [load](load.md): a key from a file
- [crypto::family::signer](../../../crypto/family/signer.md): the keys that sign
- [sgcl::net::ssh::private_key](README.md)
