[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [certificate](README.md)

# sgcl::crypto::openpgp::certificate::to_armor

```cpp
string to_armor() const;
```

Returns the certificate as ASCII armor, `-----BEGIN PGP PUBLIC KEY BLOCK-----`, without a CRC (RFC 9580 §6.1): the
packets as they were read or made, what is sent to a correspondent or published on a keyserver.

## Parameters

None.

## Return value

The armored text.

## Complexity

Linear in the size of the certificate.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    string text = key.public_certificate().to_armor();
    println("{}", text.starts_with("-----BEGIN PGP PUBLIC KEY BLOCK-----"));
    println("{}", crypto::openpgp::certificate::parse(text.as_span())->user_ids()[0]);
}
```

Output:

```text
true
Ada <ada@example.org>
```

## See also

- [to_bytes](to_bytes.md): the binary form
- [parse](parse.md): the reverse
- [sgcl::crypto::openpgp::certificate](README.md)
