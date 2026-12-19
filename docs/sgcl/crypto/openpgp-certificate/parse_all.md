[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [certificate](README.md)

# sgcl::crypto::openpgp::certificate::parse_all

```cpp
static expected<vector<certificate>, error> parse_all(span<const byte> data);
```

Reads every certificate of a keyring, armored or binary, one after the other, each as [parse](parse.md) reads it: a
`gpg --export` of several keys, a file of a team's certificates, a WKD or keyserver answer.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the keyring, armored or binary; at most 64 MiB |

## Return value

The certificates in their order, or an [error](../error/README.md): [errc::malformed](../errc.md) for a keyring above 64
MiB or of more than 10 000 certificates, and the errors of [parse](parse.md).

## Complexity

Linear in the size of `data`, and one signature check per binding; each certificate's checks hash at most 16 times the
keyring and 1 MiB.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto a = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    auto b = crypto::openpgp::secret_key::generate({.user_ids = {"Bob <bob@example.org>"}});
    vector<byte> keyring = a.public_certificate().to_bytes();
    keyring.append_range(b.public_certificate().to_bytes());

    auto all = crypto::openpgp::certificate::parse_all(keyring);
    for (const auto& cert : all.value()) {
        println("{}", cert.user_ids()[0]);
    }
}
```

Output:

```text
Ada <ada@example.org>
Bob <bob@example.org>
```

## See also

- [parse](parse.md): one certificate
- [sgcl::crypto::openpgp::certificate](README.md)
