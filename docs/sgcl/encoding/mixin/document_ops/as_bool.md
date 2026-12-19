[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [document_ops](README.md)

# sgcl::encoding::mixin::document_ops\<D\>::as_bool

```cpp
optional<bool> as_bool() const noexcept;       // (1)
bool as_bool(bool fallback) const noexcept;    // (2)
```

The value as a `bool`, where a conversion exists ([the kinds and their conversions](README.md)).

1. The value as a C++ cast gives it, completed by a string: a boolean its value, a number `true` when it is not 0
   (NaN among them), a string `"true"` or `"false"` its value, a string that is a number in the format's grammar
   `true` when the number is not 0. `nullopt` where no conversion exists: any other string (`"yes"`, `"True"`,
   `""`), null, a collection, a member that is not there and a kind of the format's own.
2. `as_bool().value_or(fallback)`: `doc["gzip"].as_bool(true)` is `true` for a member that is not there and for
   `"yes"`, and `false` for the number 0.

The spellings of a format's own booleans are the format's: YAML's `True` and `TRUE` are booleans, YAML 1.1's
`yes` a string; a string is read as a boolean only as `true` or `false`.

## Parameters

| Parameter | Description |
|---|---|
| `fallback` | what (2) gives where no conversion to `bool` exists |

## Return value

- (1) The value converted to `bool`, or `nullopt` where no conversion exists.
- (2) The value, or `fallback`.

## Complexity

Constant for a number or a boolean of json, cbor and a property list; linear in the length of the text of a
number or a boolean of toml and yaml, of a number of json::token, of a number json keeps as its text (an integer
literal that neither `int64_t` nor `uint64_t` holds, any non-integer under `keep_number_text`), and of a string.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::json doc = encoding::json::parse(
        R"({"tls": true, "debug": "true", "level": 0, "mode": "on"})").value();
    println("{} {} {} {}", doc["tls"].as_bool(), doc["debug"].as_bool(), doc["level"].as_bool(),
            doc["mode"].as_bool());
    println("{} {} {}", doc["level"].as_bool(true), doc["mode"].as_bool(true),
            doc["gzip"].as_bool(true));
    encoding::yaml y = encoding::yaml::parse("[TRUE, yes]").value();
    println("{} {}", y[0].as_bool(false), y[1].as_bool(false));
}
```

Output:

```text
true true false nullopt
false true true
true false
```

## See also

- [is_bool](is_bool.md): whether the value is a boolean
- [as_int](as_int.md): the value as an integer
- [sgcl::encoding::mixin::document_ops\<D\>](README.md)
