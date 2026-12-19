[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [document_ops](README.md)

# sgcl::encoding::mixin::document_ops\<D\>::as_uint

```cpp
optional<uint64_t> as_uint() const noexcept;           // (1)
uint64_t as_uint(uint64_t fallback) const noexcept;    // (2)
```

The value as an `uint64_t`, where a conversion exists, as [as_int](as_int.md) gives it within `int64_t`
([the kinds and their conversions](README.md)).

1. The value as a C++ cast gives it, completed by a number read from a string: a floating-point number truncated
   toward zero (`2.5` is 2, `-0.5` is 0), a boolean 1 or 0, a string that is a number in the format's grammar its
   number. `nullopt` where no conversion exists: a negative number (`-1`, `-2.7`), one of 2^64 or more, where a
   C++ cast is undefined, a string that is no number, null, a collection, a member that is not there and a kind of
   the format's own. A fraction with more digits than a double keeps, of a text, is converted as its nearest
   `double`: `"18446744073709551615.5"` is `nullopt`, its double 2^64 past the range.
2. `as_uint().value_or(fallback)`: `-1`, `"abc"` and null give the fallback, `2.5` gives 2 and `true` 1.

Every member has both forms, toml too: its integers are signed, and a negative one has no `uint64_t`.

## Parameters

| Parameter | Description |
|---|---|
| `fallback` | what (2) gives where no conversion to `uint64_t` exists |

## Return value

- (1) The value converted to `uint64_t`, or `nullopt` where no conversion exists.
- (2) The value, or `fallback`.

## Complexity

Constant for a number or a boolean of json, cbor and a property list; linear in the length of the text of a
number of toml, yaml and json::token, of a number json keeps as its text (an integer literal that neither `int64_t` nor
`uint64_t` holds, any non-integer under `keep_number_text`), and of a string.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::json doc = encoding::json::parse(
        R"([18446744073709551615, 1e19, -1, 2.5, 18446744073709551616, "42"])").value();
    for (auto& v : doc.elements()) {
        println("{} -> {} {}", v.to_string(), v.as_uint(), v.as_uint(0));
    }
    encoding::toml t = encoding::toml::parse("size = 0xFF").value();
    println(t["size"].as_uint(0));
}
```

Output:

```text
18446744073709551615 -> 18446744073709551615 18446744073709551615
10000000000000000000 -> 10000000000000000000 10000000000000000000
-1 -> nullopt 0
2.5 -> 2 2
18446744073709551616 -> nullopt 0
"42" -> 42 42
255
```

## See also

- [is_uint](is_uint.md): whether the value is a number, a whole number an `uint64_t` holds
- [as_int](as_int.md): the value as an `int64_t`
- [sgcl::encoding::mixin::document_ops\<D\>](README.md)
