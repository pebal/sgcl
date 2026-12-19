[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [secret_key](README.md)

# sgcl::crypto::openpgp::secret_key::operator=

```cpp
secret_key& operator=(secret_key&& other) noexcept;    // (1)
secret_key& operator=(const secret_key&) = delete;     // (2)
```

1. Takes the key of `other` over, in place of this one. The move copies the handle's one word: `other` still names
   the same key, and a [close](close.md) of either closes both.
2. A key is not copied by an assignment: a second one is asked for by name, with [clone](clone.md).

## Parameters

| Parameter | Description |
|---|---|
| `other` | the key taken over |

## Return value

`*this`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"old <old@example.org>"}});
    key = crypto::openpgp::secret_key::generate({.user_ids = {"new <new@example.org>"}});
    println("{}", key.public_certificate().user_ids()[0]);
}
```

Output:

```text
new <new@example.org>
```

## See also

- [(constructor)](openpgp-secret_key.md): the same for a construction
- [sgcl::crypto::openpgp::secret_key](README.md)
