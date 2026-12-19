[sgcl](../../README.md) › [encoding](../README.md) › [toml](README.md)

# sgcl::encoding::toml::value_kind

```cpp
encoding::value_kind value_kind() const noexcept;
```

The kind of the value in the names every tree format shares, a [value_kind](../value_kind.md): a table is `map`, an
integer and a float `number`, the four dates and times `other`; toml has no `null` and no `bytes`. It is what the
family [document](../family/document.md) asks of every member, and what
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
    encoding::toml t = encoding::toml::parse("a = [true, 1, 1.5, 'x', [], {}, 1979-05-27]").value();
    for (auto& v : t["a"].elements()) {
        print("{} ", names[to_underlying(v.value_kind())]);
    }
    println();
}
```

Output:

```text
boolean number number string array map other 
```

## See also

- [type](type.md): the kind in the format's own names
- [value_kind](../value_kind.md): the kinds every format shares
- [sgcl::encoding::toml](README.md)
