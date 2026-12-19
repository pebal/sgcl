[sgcl](../../README.md) › [encoding](../README.md) › [json](README.md)

# sgcl::encoding::json::as_string

```cpp
string as_string() const;
```

The text of the value whatever its kind, the text a json is as a member of
[sgcl::family::text](../../core/family/text.md):

- a string: its characters with the escapes of the text decoded, the value's own
  [string](../../core/string/README.md), shared, not copied;
- a number: its shortest form, the digits [to_string](to_string.md) writes (`1e30` is `1e+30`, `2.0` is `2`);
  a number kept as its literal (an integer past `uint64_t`, any number with
  [options](../json-options.md)`::keep_number_text`) its literal;
- a boolean `true` or `false`; null `""`;
- an array or an object: its [to_string](to_string.md).

Whether the value is a string is [is_string](is_string.md); a read that takes a string alone, with a fallback
for every other kind, asks it first: `name.is_string() ? name.as_string() : fallback`. The conversions of
[mixin::document_ops](../mixin/document_ops/README.md) read a string's characters as a number in JSON's grammar
(RFC 8259): `as_int()` of `"8080"` is 8080 and of `"1e2"` 100, and `"0x1F"`, `"+1"` and `" 8080"` are no number,
`nullopt`.

## Parameters

None.

## Return value

The text of the value.

## Complexity

Constant for a string; linear in the size of the value for an array or an object.

## Exceptions

`length_error` when the text of an array or an object would pass a string's size; the value is unchanged.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::json doc = encoding::json::parse(R"({"user": {"name": "Ala ❤", "id": 7, "big": 1e30,
        "admin": false, "tags": ["a"], "note": null}})").value();
    for (auto& [key, value] : doc["user"].members()) {
        println("{}: '{}' {}", key, value.as_string(), value.is_string());
    }
    auto name = doc["user"]["name"];
    auto id = doc["user"]["id"];
    println("{} {}", name.is_string() ? name.as_string() : string("?"),
            id.is_string() ? id.as_string() : string("?"));
}
```

Output:

```text
name: 'Ala ❤' true
id: '7' false
big: '1e+30' false
admin: 'false' false
tags: '["a"]' false
note: '' false
Ala ❤ ?
```

## See also

- [is_string](is_string.md): whether the value is a string
- [to_string](to_string.md): the text of the value as JSON, a string with its quotes
- [number_text](number_text.md): the literal of a number kept as text
- [as_int](../mixin/document_ops/as_int.md): a string's number, where it is one
- [sgcl::encoding::json](README.md)
