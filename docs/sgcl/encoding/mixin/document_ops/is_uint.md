[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [document_ops](README.md)

# sgcl::encoding::mixin::document_ops\<D\>::is_uint

```cpp
bool is_uint() const noexcept;
```

Whether the value is a number whose value is a whole number from 0 to 2^64 − 1, however the format holds it:
`1`, `2.0`, `1e19`, 2^64 − 1. `false` for a negative number, a fraction, 2^64 and past it, and for every value that
is no number: a boolean, a string (`"42"` among them), null, a collection and a kind of the format's own. It asks
of the kind and the value, as [is_int](is_int.md) does within `int64_t`
([the kinds and their conversions](README.md)); whether a conversion to `uint64_t` exists is
[as_uint](as_uint.md)`()`.

Where the number is kept as its text — a number of toml and yaml, a json literal past 64 bits or kept by
`keep_number_text` — the value the text writes decides: `9007199254740993.5`, whose nearest double is whole, is
`false`, and `18446744073709551615.0`, whose nearest double is 2^64, is 2^64 − 1, `true`. A number kept as a
double — a json literal with a fraction or an exponent, a cbor float, a property list's real — is that double: the
json literal `9007199254740993.5` is the double 9007199254740994, `true`, and `18446744073709551615.0` the double
2^64, `false`.

## Parameters

None.

## Return value

`true` when the value is a number, a whole number an `uint64_t` holds.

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
    encoding::json doc =
        encoding::json::parse(R"([18446744073709551615, -1, 1e19, 2.5, "42"])").value();
    for (auto& v : doc.elements()) {
        println("{} {} {}", v.to_string(), v.is_uint(), v.is_int());
    }
}
```

Output:

```text
18446744073709551615 true false
-1 false true
10000000000000000000 true false
2.5 false false
"42" false false
```

## See also

- [as_uint](as_uint.md): the value as an `uint64_t`
- [is_int](is_int.md): within `int64_t`
- [sgcl::encoding::mixin::document_ops\<D\>](README.md)
