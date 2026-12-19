[sgcl](../../../README.md) › [net](../../README.md) › [sasl](../README.md) › [scram_credentials](README.md)

# sgcl::net::sasl::scram_credentials::to_string

```cpp
crypto::secret_text to_string() const;
```

The credentials in RFC 5803's form, a line for a file or a database column:
`SCRAM-SHA-256$<iterations>:<salt>$<StoredKey>:<ServerKey>`, the bytes in base64. The text carries both keys, so it is
a secret: a [crypto::secret_text](../../../crypto/secret_text/README.md), written straight into its storage, which
zeroes the bytes when it lets go of them, and never a `string`. It is read where it is used, through its
[as_string_view](../../../crypto/secret_text/as_string_view.md): `parse(c.to_string().as_string_view())` reads it
back ([parse](parse.md)).

## Parameters

None.

## Return value

The text, a `crypto::secret_text`.

## Complexity

Linear in the bytes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sasl.h>

using namespace sgcl;

int main() {
    auto c = net::sasl::scram_credentials::derive("pencil", net::sasl::scram_hash::sha256,
                                                  vector<byte>(16), 4096);
    crypto::secret_text text = c.to_string();   // the keys are in it: a secret
    string_view v = text.as_string_view();
    println("{}", v.substr(0, v.find("$", 14)));
}
```

Output:

```text
SCRAM-SHA-256$4096:AAAAAAAAAAAAAAAAAAAAAA==
```

## See also

- [parse](parse.md)
- [scram_credentials](README.md)
