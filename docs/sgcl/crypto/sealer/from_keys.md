[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::from_keys

```cpp
static expected<sealer, error> from_keys(span<const byte> primary,
                                         span<const secret_bytes> previous);
```

Makes a set of a primary key and earlier ones that still open what they sealed, each of 32 bytes, their ids derived
from them, in their order: a rotation done outside the program, the keys handed to it by its deployment. Every key's
`created` is now.

## Parameters

| Parameter | Description |
|---|---|
| `primary` | the 32 bytes of the key that seals |
| `previous` | the earlier keys, 32 bytes each; at most 1023: an array, a `std::array` or a `std::vector` of [secret_bytes](../secret_bytes/README.md) |

## Return value

The set, or an [error](../error/README.md) [errc::invalid_key](../errc.md) when a key is not 32 bytes long, two keys
have one id (the same key twice) or there are more than 1024 keys.

## Complexity

Quadratic in the number of keys, at most 1024: each new id is looked for among those before it.

## Exceptions

None.

## Notes

`previous` is a view of the caller's keys: each is copied once, into the set's own block of plain memory, zeroed when
the last copy of the set goes. An `sgcl::vector` of them converts too, but its managed block holds each 32-byte key
inline, in managed memory until the collector frees it: the keys are passed from an array on the stack.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::secret_bytes old_key = crypto::random::secret(32);
    auto old_set = crypto::sealer::from_key(old_key);
    auto sealed = old_set->seal(string("kept").as_span(), "notes");

    crypto::secret_bytes previous[] = {old_key.clone()};
    auto set = crypto::sealer::from_keys(crypto::random::secret(32), previous);
    println("{} {}", set->keys().size(), string(set->open(sealed, "notes").value()));
}
```

Output:

```text
2 kept
```

## See also

- [from_key](from_key.md): a set of one key
- [rotate](rotate.md): a rotation done by the program
- [sgcl::crypto::sealer](README.md)
