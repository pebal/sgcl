[sgcl](../../README.md) › [txt](../README.md) › [fuzzy_pattern](README.md)

# sgcl::txt::fuzzy_pattern::pattern

```cpp
const string& pattern() const;
```

The pattern as it was given.

## Parameters

None.

## Return value

The pattern.

## Complexity

Constant.

## Exceptions

`std::logic_error` on an empty handle (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    println(txt::fuzzy_pattern("fuzh").pattern());
}
```

Output:

```text
fuzh
```

## See also

- [sgcl::txt::fuzzy_pattern](README.md)
