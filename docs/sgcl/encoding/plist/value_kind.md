[sgcl](../../README.md) › [encoding](../README.md) › [plist](README.md)

# sgcl::encoding::plist::value_kind

```cpp
encoding::value_kind value_kind() const noexcept;
```

The kind of the value in the names every tree format shares, a [value_kind](../value_kind.md): a dictionary is
`map`, an integer and a real `number`, data `bytes`, a date and a UID `other`; a property list has no `null`. It is
what the family [document](../family/document.md) asks of every member, and what
[mixin::document_ops](../mixin/document_ops/README.md) works its conversions out of; [type](type.md) gives the
format's own kind.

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
#include <sgcl/core.h>
#include <sgcl/core/utility.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

constexpr const char* names[] = {"null", "boolean", "number", "string", "bytes", "array", "map",
                                 "other"};

int main() {
    encoding::plist p = encoding::plist::array({true, 5, "a", encoding::plist::data(vector<byte>(1)),
                                                encoding::plist::uid(1)});
    for (auto& v : p.elements()) {
        print("{} ", names[to_underlying(v.value_kind())]);
    }
    println();
}
```

Output:

```text
boolean number string bytes other 
```

## See also

- [type](type.md): the kind in the format's own names
- [value_kind](../value_kind.md): the kinds every format shares
- [sgcl::encoding::plist](README.md)
