[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [public_key](README.md)

# sgcl::net::ssh::public_key::certified_for

```cpp
bool certified_for(string_view user, const public_key& authority) const noexcept;
```

Whether the key is a user certificate that `authority` signed for `user`: its signature verifies under the authority's
key, it is of the user type, valid now, names `user` among its principals, and has no critical option but
`force-command` and `source-address` (each once). What a [server](../server/README.md)'s `check_public_key` asks
when it trusts an authority: a callback that compares the authority alone would let a certificate in as any user,
for whichever principals it names. The certificate's `source-address` is the server's to hold to the client's
address, which it does before it asks. A check answering this `bool` lets the certificate in with no authorized_keys
line, held by its own extensions and `force-command` alone; one answering
[authorized_keys::allows](../authorized_keys/allows.md) holds it to its authority's line too.

## Parameters

| Parameter | Description |
|---|---|
| `user` | the user logging in |
| `authority` | the certificate authority's key |

## Return value

Whether the key is such a certificate; `false` for a plain key, an empty one, a host certificate, another authority's.

## Complexity

Linear in the blob, and the certificate's signature checked.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    net::ssh::public_key ca =
        net::ssh::public_key::parse(io::read_text("tests/net/ssh/testdata/ca.pub"));
    net::ssh::public_key cert =
        net::ssh::public_key::parse(io::read_text("tests/net/ssh/testdata/ed25519-cert.pub"));
    println("{} {}", cert.certified_for("alice", ca), cert.certified_for("root", ca));
    net::ssh::public_key plain =
        net::ssh::public_key::parse(io::read_text("tests/net/ssh/testdata/ed25519.pub"));
    println("{}", plain.certified_for("alice", ca));
}
```

Output:

```text
true false
false
```

## See also

- [certificate](certificate.md), [is_certificate](is_certificate.md)
- [server](../server/README.md): `check_public_key`
- [authorized_keys::allows](../authorized_keys/allows.md): cert-authority lines
- [sgcl::net::ssh::public_key](README.md)
