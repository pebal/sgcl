[sgcl](../../../README.md) › [net](../../README.md) › [acme](../README.md) › [account_key](README.md)

# sgcl::net::acme::account_key::from_key

```cpp
static expected<account_key, io::error> from_key(const req::declares<crypto::family::signer> auto& key);
```

The account key of a private key the program holds. The key is a
[crypto::family::signer](../../../crypto/family/signer.md) of a kind ACME signs its requests with (RFC 8555 §6.2,
JWS): ECDSA on [P-256](../../../crypto/p256-private_key/README.md) (ES256) or P-384 (ES384),
[Ed25519](../../../crypto/ed25519-private_key/README.md) (EdDSA), or [RSA](../../../crypto/rsa-private_key/README.md)
(RS256), a list the function closes; a key of another kind, P-521, Ed448 or a signer of the program's own among them,
does not compile. An RSA key under 2048 bits is refused, as [from_pem](from_pem.md) refuses it.

The key is cloned into the handle's own unmanaged block, never into managed memory; the program's key stays the
program's.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the private key, cloned |

## Return value

The key, or an `io::error` of op `"acme key"`: `crypto::errc::unsupported` for an RSA key under 2048 bits, a key the
account does not take; its clone is closed before the error is returned, and the program's key stays the program's.

## Complexity

Linear in the size of the key, and for RSA the check of its modulus.

## Exceptions

`logic_error` when the key was moved from, as every operation on such a key.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/acme.h>

using namespace sgcl;

// A kind of key from_key takes
template<class K>
concept acme_key = requires(const K& k) {
    net::acme::account_key::from_key(k);
};

int main() {
    auto ec = crypto::p384::private_key::generate();
    auto key = net::acme::account_key::from_key(ec);
    println("{}", key->algorithm() == net::acme::key_algorithm::es384);
    println("{} {}", acme_key<crypto::rsa::private_key>, acme_key<crypto::p521::private_key>);
}
```

Output:

```text
true
true false
```

## See also

- [from_pem](from_pem.md): a key of a PEM text
- [crypto::family::signer](../../../crypto/family/signer.md): the keys that sign
- [sgcl::net::acme::account_key](README.md)
