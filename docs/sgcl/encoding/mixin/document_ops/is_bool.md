[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [document_ops](README.md)

# sgcl::encoding::mixin::document_ops\<D\>::is_bool

```cpp
bool is_bool() const noexcept;
```

Whether the value is a boolean: its [value_kind](../../value_kind.md) is `boolean`. It asks of the kind alone
([the kinds and their conversions](README.md)): a number, the string `"true"` and every other string are no
boolean, though [as_bool](as_bool.md) converts them.

## Parameters

None.

## Return value

`true` when the value is a boolean.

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
    encoding::json doc =
        encoding::json::parse(R"([true, 0, "false", "1", "yes", null, []])").value();
    for (auto& v : doc.elements()) {
        println("{} {} {}", v.to_string(), v.is_bool(), v.as_bool());
    }
}
```

Output:

```text
true true true
0 false false
"false" false false
"1" false true
"yes" false nullopt
null false nullopt
[] false nullopt
```

## See also

- [as_bool](as_bool.md): the value as a `bool`
- [value_kind](../../value_kind.md): the kind of a value
- [sgcl::encoding::mixin::document_ops\<D\>](README.md)
