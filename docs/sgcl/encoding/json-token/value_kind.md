[sgcl](../../README.md) › [encoding](../README.md) › [json](../json/README.md) › [token](README.md)

# sgcl::encoding::json::token::value_kind

```cpp
encoding::value_kind value_kind() const noexcept;
```

The kind of the token in the names every tree format shares, a [value_kind](../value_kind.md): a key and a string
are `string`, a number `number`, a boolean `boolean`, null `null`, and a bracket `other`. It is what the
conversions of [mixin::document_ops](../mixin/document_ops/README.md) are worked out of; [type](type.md) gives
the token's own [kind](../json-token-kind.md), which tells a key from a string and one bracket from another.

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
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::json::reader r(string(R"({"a": "x"})"));
    while (auto t = r.next()) {
        println("{} {}", t->text(), t->value_kind() == encoding::value_kind::string);
    }
}
```

Output:

```text
{ false
a true
x true
} false
```

## See also

- [type](type.md): the token's own kind
- [value_kind](../value_kind.md): the kinds every format shares
- [sgcl::encoding::json::token](README.md)
