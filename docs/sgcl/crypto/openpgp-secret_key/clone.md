[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [secret_key](README.md)

# sgcl::crypto::openpgp::secret_key::clone

```cpp
secret_key clone() const;
```

Returns a second key of the same secrets and certificate, with secret parts of its own (in its state up to 64 bytes a
part, in plain memory past that, as [secret_key](README.md#how-it-works) says): one more place the secrets lie, asked
for by name, zeroed when that key goes in turn. Nothing secret is shared between the two: an RSA key's words (d, p, q
and the CRT values) are copied too, so a clone costs a copy of the key. What a `vector<secret_key>` for
[decrypt](../openpgp-decrypt.md) is filled with while the program keeps its own.

## Parameters

None.

## Return value

A key of the same secrets.

## Complexity

Linear in the size of the key.

## Exceptions

`logic_error` after [close](close.md).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    vector<crypto::openpgp::certificate> to = {key.public_certificate()};
    auto message = crypto::openpgp::encrypt(string("for the copy").as_span(), to);

    vector<crypto::openpgp::secret_key> keys;
    keys.push_back(key.clone());
    println("{}", string(crypto::openpgp::decrypt(*message, keys)->data.as_span()));
}
```

Output:

```text
for the copy
```

## See also

- [(constructor)](openpgp-secret_key.md): the move
- [sgcl::crypto::openpgp::secret_key](README.md)
