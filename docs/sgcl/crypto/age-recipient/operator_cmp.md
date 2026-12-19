[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [recipient](README.md)

# sgcl::crypto::age::operator== (sgcl::crypto::age::recipient)

```cpp
friend bool operator==(const recipient& a, const recipient& b) noexcept;
```

Whether `a` and `b` are the same key of the same kind; `!=` is its negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the recipients |

## Return value

`true` when they are the same key.

## Complexity

Linear in the key's length.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto a = crypto::age::identity::generate();
    auto b = crypto::age::identity::generate();
    println("{} {}", a.to_recipient() == a.to_recipient(), a.to_recipient() == b.to_recipient());
}
```

Output:

```text
true false
```

## See also

- [sgcl::crypto::age::recipient](README.md)
