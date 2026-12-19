[sgcl](../../README.md) › [crypto](../README.md) › [jose](../jose.md) › [jwk](README.md)

# sgcl::crypto::jose::jwk::operator==

```cpp
friend bool operator==(const jwk& a, const jwk& b) noexcept;
```

Whether two handles are the same key: two copies of one handle, or two keys of the same kind, both private or both
public, of the same public members and, for private keys, the same private members, compared in constant time. A
private key and its public half are not equal; their [thumbprints](thumbprint.md) are. A key after its
[close](close.md) is equal only to itself, a copy of its handle: its key is gone, and two different keys of which one
is closed are never equal. The comparison never throws, a [close](close.md) of either key on another thread beside it
included: it answers `false` then, never an error.

## How it works

Two copies of one handle are equal at once, with nothing read. Otherwise both keys are held in use for the whole
comparison, and their states are read directly under the two uses: a key closed before the comparison makes the
answer `false`, and one closed during it is zeroed only when the comparison ends. The kinds and the public members
are compared first; for two private keys the private members of each are then written side by side into plain
memory zeroed when it goes, two blocks the size of a key's private members, and compared in constant time.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the keys |

## Return value

`true` for the same key.

## Complexity

Linear in the size of the keys.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::jose::jwk::generate(crypto::jose::algorithm::es256);
    auto again = crypto::jose::jwk::parse(key.to_private_json().as_string_view());
    println("{} {}", *again == key, key.public_key() == key);
}
```

Output:

```text
true false
```

## See also

- [thumbprint](thumbprint.md)
- [sgcl::crypto::jose::jwk](README.md)
