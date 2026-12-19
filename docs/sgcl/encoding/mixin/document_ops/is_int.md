[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [document_ops](README.md)

# sgcl::encoding::mixin::document_ops\<D\>::is_int

```cpp
bool is_int() const noexcept;
```

Whether the value is a number whose value is a whole number an `int64_t` holds, however the format holds it:
`8080`, `2.0`, `1e2`, `-0.0`, `-9223372036854775808`. `false` for a fraction (`1.5`), a number past the range
of `int64_t` (2^63, 2^64 − 1, `1e30`), and for every value that is no number: a boolean, a string (`"8080"` among
them), null, a collection and a kind of the format's own. It asks of the kind and the value
([the kinds and their conversions](README.md)); whether a conversion to `int64_t` exists is
[as_int](as_int.md)`()`, which gives 8080 for the string `"8080"` and 1 for `1.5`.

Where the number is kept as its text — a number of toml and yaml, a json literal past 64 bits or kept by
`keep_number_text` — the value the text writes decides, not its double: `false` for a fraction whose nearest
double is a whole number (`9007199254740993.5`, `0.99999999999999999`, `1e-400`) and for a whole number below
`INT64_MIN` (`-9223372036854775809`, whose nearest double is `INT64_MIN` itself). A number kept as a double — a
json literal with a fraction or an exponent, a cbor float, a property list's real — is that double, and the
question is the double's: the json literal `9007199254740993.5` is the double 9007199254740994 and
`-9223372036854775809.0` the double −2^63, both `true`.

Go's `encoding/json` refuses `2.0` and `1e2` for an `int64`; here they are whole numbers an `int64_t` holds, since
JSON's grammar does not tell `2.0` from `2`.

## Parameters

None.

## Return value

`true` when the value is a number, a whole number an `int64_t` holds.

## Complexity

Constant for json, cbor and a property list, and for a value that is no number; linear in the length of the text
of a number of toml, yaml and json::token, and of a number json keeps as its text (an integer literal that
neither `int64_t` nor `uint64_t` holds, any non-integer under `keep_number_text`).

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::json doc = encoding::json::parse(
        R"([8080, 2.0, 1e2, 1.5, 1e30, -9223372036854775809, true, "8080"])").value();
    for (auto& v : doc.elements()) {
        println("{} {} {}", v.to_string(), v.is_int(), v.as_int());
    }
}
```

Output:

```text
8080 true 8080
2 true 2
100 true 100
1.5 false 1
1e+30 false nullopt
-9223372036854775809 false nullopt
true false 1
"8080" false 8080
```

## See also

- [as_int](as_int.md): the value as an `int64_t`
- [is_uint](is_uint.md), [is_double](is_double.md): the same of the other numbers
- [is_integer](../../json/is_integer.md): json's question of an integer, `is_int() || is_uint()`
- [sgcl::encoding::mixin::document_ops\<D\>](README.md)
