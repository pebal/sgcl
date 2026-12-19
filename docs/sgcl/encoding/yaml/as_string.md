[sgcl](../../README.md) › [encoding](../README.md) › [yaml](README.md)

# sgcl::encoding::yaml::as_string

```cpp
string as_string() const;
```

The text of the node whatever its kind, the text a yaml is as a member of
[sgcl::family::text](../../core/family/text.md):

- a string: its characters, the node's own [string](../../core/string/README.md), shared, not copied;
- a boolean, an integer or a float: its text as it was written ([text](text.md)), `True`, `0o14`, `1e3`;
- null: `""`, however it was written (`~`, `null`, nothing);
- a sequence or a mapping: its document, [to_string](to_string.md).

Whether the node is a string is [is_string](is_string.md); a read that takes a string alone, with a fallback for
every other kind, asks it first: `name.is_string() ? name.as_string() : fallback`. The conversions of
[mixin::document_ops](../mixin/document_ops/README.md) read a number's text, and a string's characters, as the
core schema reads a plain scalar (YAML 1.2 §10.3.2): `0x`, `0o`, `.inf` and `.nan` — `as_int()` of the string
`"0x1F"` is 31; a string converts to a boolean only as `true` or `false`, and `True` or YAML 1.1's `yes` is
`nullopt`.

## Parameters

None.

## Return value

The text of the node.

## Complexity

Constant for a string; linear in the length of the text of a scalar, and in the size of a collection.

## Exceptions

`length_error` when the text of a collection would pass a string's size; the node is unchanged.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto v = encoding::yaml::parse("[0o17, 0x1F, -12, 1.0, True, ~, plain, '12', yes]").value();
    for (const auto& e : v.elements()) {
        println("'{}' {} {} {}", e.as_string(), e.is_string(), e.as_int(-1), e.as_bool(false));
    }
}
```

Output:

```text
'0o17' false 15 true
'0x1F' false 31 true
'-12' false -12 true
'1.0' false 1 true
'True' false 1 true
'' false -1 false
'plain' true -1 false
'12' true 12 true
'yes' true -1 false
```

## See also

- [is_string](is_string.md): whether the node is a string
- [text](text.md): a scalar's text as written
- [to_string](to_string.md): the document
- [as_int](../mixin/document_ops/as_int.md): a string's number, where it is one
- [sgcl::encoding::yaml](README.md)
