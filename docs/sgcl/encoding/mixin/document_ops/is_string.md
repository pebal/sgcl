[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [document_ops](README.md)

# sgcl::encoding::mixin::document_ops\<D\>::is_string

```cpp
bool is_string() const noexcept;
```

Whether the value is a string: its [value_kind](../../value_kind.md) is `string` — a text string of CBOR, a
string of a property list, a key or a string token of a JSON reader. It asks of the kind alone
([the kinds and their conversions](README.md)), as [sgcl::family::text](../../../core/family/text.md)'s
`is_string()` does: the class's `as_string()` gives a text of every kind, a number's and a collection's too, and
this says which of them is a string value of its own. A read of a string node alone, with a fallback for every
other kind, is `v.is_string() ? v.as_string() : fallback`.

json, toml and yaml have their own `is_string()` of the same meaning, which hides this one
([json::is_string](../../json/is_string.md)).

## Parameters

None.

## Return value

`true` when the value is a string.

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
    encoding::cbor c =
        encoding::cbor::array({"8080", 8080, encoding::cbor::bytes(vector<byte>(2))});
    for (auto& v : c.elements()) {
        string text = v.is_string() ? v.as_string() : string("?");
        println("{} {} {}", v.as_string(), v.is_string(), text);
    }
}
```

Output:

```text
8080 true 8080
8080 false ?
h'0000' false ?
```

## See also

- [as_int](as_int.md): a string's number, where it is one
- [value_kind](../../value_kind.md): the kind of a value
- [sgcl::encoding::mixin::document_ops\<D\>](README.md)
