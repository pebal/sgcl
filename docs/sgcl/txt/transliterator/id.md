[sgcl](../../README.md) › [txt](../README.md) › [transliterator](README.md)

# sgcl::txt::transliterator::id

```cpp
const string& id() const noexcept;
```

The transform's ID: as given to [find](find.md) or [from_rules](from_rules.md); of an [inverse](inverse.md), the
inverse's.

## Parameters

None.

## Return value

The ID.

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
    txt::transliterator t("NFD; Lower");
    println("{} | {}", t.id(), t.inverse().id());
    return 0;
}
```

Output:

```text
NFD; Lower | Any-Upper; Any-NFC
```

## See also

- [transliterator](README.md)
