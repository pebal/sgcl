[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [private_key](README.md)

# sgcl::net::ssh::private_key::sign

```cpp
vector<byte> sign(span<const byte> data) const;
```

The signature blob of data by the key's algorithm (RFC 4253 §6.6): the algorithm's name and the signature, as SSH
carries it — ssh-ed25519, ecdsa-sha2-nistp256, -nistp384 or -nistp521 (a hedged RFC 6979 nonce), rsa-sha2-512. What
[public_key::verify](../public_key/verify.md) checks.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the data signed, any contiguous memory, read during the call |

## Return value

The signature blob.

## Complexity

One signature.

## Exceptions

- `std::logic_error` when the handle is empty (default-constructed), and after [close](close.md).
- `std::runtime_error` when the key is RSA and its signature does not verify with its public key: a fault in the
  computation, which would give the key's factors away, so no signature is given out.

The key is left as it was. An open Ed25519 or ECDSA key throws nothing.

## Notes

The library's own signing does not let the exception out: a client's publickey authentication ends with
`net::errc::ssh_auth_failed` ([client::connect](../client/connect.md)), a server's host key ends that connection's
key exchange ([server](../server/README.md)).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    net::ssh::private_key key = net::ssh::private_key::generate();
    string message = "message";
    string other = "other";
    vector<byte> sig = key.sign(message.as_span());
    println("{} {}", key.public_key().verify(message.as_span(), sig),
            key.public_key().verify(other.as_span(), sig));
}
```

Output:

```text
true false
```

## See also

- [public_key::verify](../public_key/verify.md)
- [sgcl::net::ssh::private_key](README.md)
