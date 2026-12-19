[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [document_ops](README.md)

# sgcl::encoding::mixin::document_ops\<D\>::is_double

```cpp
bool is_double() const noexcept;
```

Whether the value is a number within a double's range, rounded to the nearest one where it has more digits than a
double keeps, NaN and the infinities among them: every integer is one (`1`, 2^64 − 1, a whole number past 64
bits). `false` for a json literal past a double's range kept as its text (`1e400`), and for every value that is no
number: a boolean, a string (`"2.5"` among them), null, a collection and a kind of the format's own. A TOML or
YAML float past the range is the infinity of its sign, and a double. It asks of the kind and the value
([the kinds and their conversions](README.md)); whether a conversion to `double` exists is
[as_double](as_double.md)`()`.

## Parameters

None.

## Return value

`true` when the value is a number within a double's range.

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
    encoding::json::options keep;
    keep.keep_number_text = true;
    encoding::json doc =
        encoding::json::parse(R"([0.1, 9007199254740993, 1e400, "2.5", false])", keep).value();
    for (auto& v : doc.elements()) {
        println("{} {} {}", v.to_string(), v.is_double(), v.as_double());
    }
    encoding::yaml y = encoding::yaml::parse("[.nan, 1e400]").value();
    println("{} {}", y[0].is_double(), y[1].as_double(0.0));
}
```

Output:

```text
0.1 true 0.1
9007199254740993 true 9007199254740992
1e400 false nullopt
"2.5" false 2.5
false false 0
true inf
```

## See also

- [as_double](as_double.md): the value as a `double`
- [is_int](is_int.md): a whole number an `int64_t` holds
- [sgcl::encoding::mixin::document_ops\<D\>](README.md)
