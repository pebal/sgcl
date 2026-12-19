[sgcl](../../README.md) › [encoding](../README.md) › [cbor](README.md)

# sgcl::encoding::cbor::value_kind

```cpp
encoding::value_kind value_kind() const noexcept;
```

The kind of the value in the names every tree format shares, a [value_kind](../value_kind.md): undefined is `null`,
a text string `string`, a byte string `bytes`, a tag, a simple value and a MessagePack extension `other`. It is what
the family [document](../family/document.md) asks of every member, and what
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
    encoding::cbor c = encoding::cbor::array({encoding::cbor(), encoding::cbor::undefined(), "a",
                                               encoding::cbor::bytes(vector<byte>(1)),
                                               encoding::cbor::tagged(1, encoding::cbor(0))});
    for (auto& v : c.elements()) {
        print("{} ", names[to_underlying(v.value_kind())]);
    }
    println();
}
```

Output:

```text
null null string bytes other 
```

## See also

- [type](type.md): the kind in the format's own names
- [value_kind](../value_kind.md): the kinds every format shares
- [sgcl::encoding::cbor](README.md)
