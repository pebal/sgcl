[sgcl](../../README.md) › [encoding](../README.md) › [cbor](README.md)

# sgcl::encoding::cbor::as_string

```cpp
string as_string() const;
```

The text of the value whatever its kind, the text a cbor is as a member of
[sgcl::family::text](../../core/family/text.md):

- a text string: its characters, the value's own [string](../../core/string/README.md), shared, not copied;
- an integer or a float: its shortest exact form, `-1`, `1.5`, `1e+30`, `NaN`, `Infinity`, `-Infinity`
  (−2^64 is `-18446744073709551616`);
- a boolean `true` or `false`; null and undefined `""`;
- anything else — a byte string, an array, a map, a tag, a simple value, an extension — its diagnostic notation,
  [to_string](to_string.md): `h'0102'`, `[1, 2]`, `1(1700000000)`.

Whether the value is a text string is [is_string](../mixin/document_ops/is_string.md) (or the kind's question
[is_text](is_text.md)); a read that takes a text string alone, with a fallback for every other kind, asks it
first: `v.is_string() ? v.as_string() : fallback`. The conversions of
[mixin::document_ops](../mixin/document_ops/README.md) read a text string's characters as a number in JSON's
grammar: `as_int()` of `"8080"` is 8080, of `"0x1F"` `nullopt`. A byte string's bytes are [as_bytes](as_bytes.md).

## Parameters

None.

## Return value

The text of the value.

## Complexity

Constant for a text string; linear in the size of the value for the rest.

## Exceptions

`length_error` when the text would pass a string's size; the value is unchanged.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::cbor time = encoding::cbor::tagged(1, encoding::cbor(1700000000));
    encoding::cbor c = encoding::cbor::array({"zażółć", -1000, 1.5, true, encoding::cbor(),
                                              encoding::cbor::bytes(vector<byte>(2)), time});
    for (auto& v : c.elements()) {
        println("{} {}", v.as_string(), v.is_string());
    }
    encoding::cbor five(5);
    println(five.is_string() ? five.as_string() : string("?"));
}
```

Output:

```text
zażółć true
-1000 false
1.5 false
true false
 false
h'0000' false
1(1700000000) false
?
```

## See also

- [as_bytes](as_bytes.md): a byte string's bytes
- [to_string](to_string.md): the diagnostic notation of any value
- [as_int](../mixin/document_ops/as_int.md): a text string's number, where it is one
- [sgcl::encoding::cbor](README.md)
