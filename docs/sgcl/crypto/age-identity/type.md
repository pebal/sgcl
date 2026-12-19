[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [identity](README.md)

# sgcl::crypto::age::identity::type

```cpp
recipient::kind type() const noexcept;
```

The kind of the identity's key, [recipient::kind](../age-recipient-kind.md).

## Parameters

None.

## Return value

The kind.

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
    println("{}", crypto::age::identity::generate().type() == crypto::age::recipient::kind::x25519);
}
```

Output:

```text
true
```

## See also

- [recipient::kind](../age-recipient-kind.md): the kinds
- [sgcl::crypto::age::identity](README.md)
