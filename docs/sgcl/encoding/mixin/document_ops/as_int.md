[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [document_ops](README.md)

# sgcl::encoding::mixin::document_ops\<D\>::as_int

```cpp
optional<int64_t> as_int() const noexcept;          // (1)
int64_t as_int(int64_t fallback) const noexcept;    // (2)
```

The value as an `int64_t`, where a conversion exists ([the kinds and their conversions](README.md)).

1. The value as a C++ cast gives it, completed by a number read from a string: a floating-point number truncated
   toward zero (`1.5` is 1, `-2.7` is -2), a boolean 1 or 0, a string that is a number in the format's grammar its
   number (`"8080"` is 8080, `"1e2"` 100, `"2.5"` 2). `nullopt` where no conversion exists: a number past the
   range of `int64_t` (`1e30`, 2^63, a whole number past 64 bits such as `-9223372036854775809`), where a C++ cast
   is undefined; a string that is no number (`"abc"`, `" 8080"`, `""`, `"true"`); null, a collection, a member that
   is not there and a kind of the format's own. A fraction with more digits than a double keeps, of a text, is
   converted as its nearest `double`: `"9223372036854775807.5"` is `nullopt`, its double 2^63 past the range.
2. `as_int().value_or(fallback)`: `j["port"].as_int(80)` is 1 for `1.5`, 1 for `true`, 8080 for `"8080"`, and 80
   for `"abc"`, null and a member that is not there.

The grammar of a string's number is the format's: JSON's in json, json::token and cbor (`"0x1F"` is no number),
TOML's in toml (`"0x1F"` is 31, `"1_000"` 1000), YAML 1.2's core schema in yaml (`"0o17"` is 15), the XML form's
in a property list (`"-0x10"` is -16).

## Parameters

| Parameter | Description |
|---|---|
| `fallback` | what (2) gives where no conversion to `int64_t` exists |

## Return value

- (1) The value converted to `int64_t`, or `nullopt` where no conversion exists.
- (2) The value, or `fallback`.

## Complexity

Constant for a number or a boolean of json, cbor and a property list; linear in the length of the text of a
number of toml, yaml and json::token, of a number json keeps as its text (an integer literal that neither `int64_t` nor
`uint64_t` holds, any non-integer under `keep_number_text`), and of a string.

## Exceptions

None.

## Notes

`if (auto v = j.as_int())` asks whether a conversion exists, not whether the value is 0: the number 0 and the
string `"0"` pass, `"abc"` does not. Whether the value is a whole number of its own is [is_int](is_int.md), which a
string never is.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::json doc = encoding::json::parse(
        R"([2, 2.0, 1e2, 2.5, -2.7, 9223372036854775808, true, "2", "0x1F", null])").value();
    for (auto& v : doc.elements()) {
        println("{:<19} {:>7} {}", v.to_string(), v.as_int(), v.as_int(-1));
    }
    if (auto port = doc[7].as_int()) {
        println("port {}", *port);
    }
}
```

Output:

```text
2                         2 2
2                         2 2
100                     100 100
2.5                       2 2
-2.7                     -2 -2
9223372036854775808 nullopt -1
true                      1 1
"2"                       2 2
"0x1F"              nullopt -1
null                nullopt -1
port 2
```

## See also

- [is_int](is_int.md): whether the value is a number, a whole number an `int64_t` holds
- [as_uint](as_uint.md): the value as an `uint64_t`
- [as_double](as_double.md): the value as a `double`
- [sgcl::encoding::mixin::document_ops\<D\>](README.md)
