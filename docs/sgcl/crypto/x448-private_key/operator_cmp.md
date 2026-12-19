[sgcl](../../README.md) › [crypto](../README.md) › [x448](../x448.md) › [private_key](README.md)

# sgcl::crypto::x448::operator== (sgcl::crypto::x448::private_key)

```cpp
friend bool operator==(const private_key& a, const private_key& b);
```

Compares the bytes of two keys in constant time, as [constant_time::equal](../constant_time/equal.md) does. The bytes
are compared as given, not clamped: two keys that differ only in the bits clamping sets compute the same secrets and
are not equal. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the keys compared |

## Return value

Whether the keys have the same 56 bytes.

## Complexity

Constant.

## Exceptions

`logic_error` when either key was moved from.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::x448::private_key::generate();
    auto other = crypto::x448::private_key::generate();
    println("{} {}", key == key.clone(), key == other);
}
```

Output:

```text
true false
```

## See also

- [clone](clone.md): a second key of the same bytes
- [sgcl::crypto::x448::private_key](README.md)
