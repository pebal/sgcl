[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [document_ops](README.md)

# sgcl::encoding::mixin::document_ops\<D\>::as_double

```cpp
optional<double> as_double() const noexcept;         // (1)
double as_double(double fallback) const noexcept;    // (2)
```

The value as a `double`, where a conversion exists ([the kinds and their conversions](README.md)).

1. Any number rounded to the nearest `double` — an integer past 2^53 loses its last digits, as Go's `float64`
   does, and so does a whole number past 64 bits — NaN and the infinities as they are, a boolean 1 or 0, a string
   that is a number in the format's grammar its number. `nullopt` where no conversion exists: a number past a
   double's range (a json literal `1e400` kept as its text), a string that is no number (`"abc"`, `"true"`), null,
   a collection, a member that is not there and a kind of the format's own. A TOML or YAML float past the range is
   read as the infinity of its sign, and below the least one as 0.
2. `as_double().value_or(fallback)`: a boolean gives 1 or 0, `"abc"` and null the fallback.

## Parameters

| Parameter | Description |
|---|---|
| `fallback` | what (2) gives where no conversion to `double` exists |

## Return value

- (1) The value converted to `double`, or `nullopt` where no conversion exists.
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
    encoding::json::options keep;
    keep.keep_number_text = true;
    encoding::json doc =
        encoding::json::parse(R"([0.1, 3, 9007199254740993, 1e400, "1.5", true])", keep).value();
    for (auto& v : doc.elements()) {
        println("{} -> {} {}", v.to_string(), v.as_double(), v.as_double(-1));
    }
    encoding::toml t = encoding::toml::parse("limit = -inf").value();
    println(t["limit"].as_double(0.0));
}
```

Output:

```text
0.1 -> 0.1 0.1
3 -> 3 3
9007199254740993 -> 9007199254740992 9007199254740992
1e400 -> nullopt -1
"1.5" -> 1.5 1.5
true -> 1 1
-inf
```

## See also

- [is_double](is_double.md): whether the value is a number within a double's range
- [as_int](as_int.md), [as_uint](as_uint.md): the value as an integer
- [sgcl::encoding::mixin::document_ops\<D\>](README.md)
