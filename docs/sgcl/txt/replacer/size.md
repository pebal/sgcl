[sgcl](../../README.md) › [txt](../README.md) › [replacer](README.md)

# sgcl::txt::replacer::size

```cpp
size_t size() const noexcept;
```

The number of pairs.

## Parameters

None.

## Return value

The number of pairs.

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
    println(txt::replacer{{"a", "b"}, {"c", "d"}}.size());
}
```

Output:

```text
2
```

## See also

- [sgcl::txt::replacer](README.md)
