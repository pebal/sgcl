[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [secret_key](README.md)

# sgcl::crypto::openpgp::secret_key::secret_key

```cpp
secret_key() = delete;                      // (1)
secret_key(secret_key&& other) noexcept;    // (2)
secret_key(const secret_key&) = delete;     // (3)
```

1. There is no empty key: one is made by [generate](generate.md) or read by [parse](parse.md).
2. Takes the key of `other` over. The key is a handle of one word, and its move copies the word: `other` still names
   the same key, and a [close](close.md) of either closes both.
3. A key is not copied by a constructor: a second one is asked for by name, with [clone](clone.md).

## Parameters

| Parameter | Description |
|---|---|
| `other` | the key taken over |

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
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    crypto::openpgp::secret_key moved(std::move(key));
    println("{}", moved.public_certificate().user_ids()[0]);
}
```

Output:

```text
Ada <ada@example.org>
```

## See also

- [operator=](operator_assign.md): the same for an assignment
- [clone](clone.md): a second key by name
- [sgcl::crypto::openpgp::secret_key](README.md)
