[sgcl](../../README.md) › [txt](../README.md) › [transliterator](README.md)

# sgcl::txt::transliterator::ids

```cpp
static vector<string> ids();
```

The IDs of the built-in transforms, sorted: each by the name that spells its scripts out (`Cyrillic-Latin`; its
other names find it too). CLDR's internal steps (`InterIndic`, `ThaiLogical`) are not listed.

## Parameters

None.

## Return value

The IDs.

## Complexity

Linear in them.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    size_t to_latin = 0;
    for (const auto& id : txt::transliterator::ids()) {
        to_latin += id.as_string_view().ends_with("-Latin") ? 1 : 0;
    }
    println("{}", to_latin);
    return 0;
}
```

Output:

```text
24
```

## See also

- [find](find.md)
- [transliterator](README.md)
