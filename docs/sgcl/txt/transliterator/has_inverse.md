[sgcl](../../README.md) › [txt](../README.md) › [transliterator](README.md)

# sgcl::txt::transliterator::has_inverse

```cpp
bool has_inverse() const noexcept;
```

Whether the transform has an inverse: every step of it one ([inverse](inverse.md)). `Han-Latin` and `Any-Latin` have
none.

## Parameters

None.

## Return value

Whether it has one.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    println("{} {}", txt::transliterator("Greek-Latin").has_inverse(), txt::transliterator("Han-Latin").has_inverse());
    return 0;
}
```

Output:

```text
true false
```

## See also

- [inverse](inverse.md)
- [transliterator](README.md)
