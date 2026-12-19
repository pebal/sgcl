[sgcl](../../README.md) › [encoding](../README.md) › [yaml](README.md)

# sgcl::encoding::yaml::value_kind

```cpp
encoding::value_kind value_kind() const noexcept;
```

The kind of the value in the names every tree format shares, a [value_kind](../value_kind.md): a sequence is
`array`, a mapping `map`, an integer and a float `number`; yaml has no `bytes` and no `other`, and a tag changes no
kind. It is what the family [document](../family/document.md) asks of every member, and what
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
    encoding::yaml y = encoding::yaml::parse("[~, true, 0o14, x, [1], {k: v}, !t 5]").value();
    for (auto& v : y.elements()) {
        print("{} ", names[to_underlying(v.value_kind())]);
    }
    println();
}
```

Output:

```text
null boolean number string array map number 
```

## See also

- [type](type.md): the kind in the format's own names
- [value_kind](../value_kind.md): the kinds every format shares
- [sgcl::encoding::yaml](README.md)
