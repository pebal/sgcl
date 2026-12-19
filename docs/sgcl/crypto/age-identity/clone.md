[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [identity](README.md)

# sgcl::crypto::age::identity::clone

```cpp
identity clone() const;
```

A second identity of the same key, a copy made on purpose; the two are zeroed each on its own.

## Parameters

None.

## Return value

The copy.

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
    auto id = crypto::age::identity::generate();
    auto copy = id.clone();
    println("{}", copy.to_recipient() == id.to_recipient());
}
```

Output:

```text
true
```

## See also

- [(constructor)](age-identity.md): an identity of a key
- [sgcl::crypto::age::identity](README.md)
