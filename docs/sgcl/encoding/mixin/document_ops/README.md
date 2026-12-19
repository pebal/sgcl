[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md)

# sgcl::encoding::mixin::document_ops\<D\>

```cpp
#include <sgcl/encoding/mixin/document_ops.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding::mixin {
    template<class D>
    class document_ops;
}
```

`sgcl::encoding::mixin::document_ops<D>` is the provider of the family
[document](../../family/document.md): the base every value of a tree format derives —
[json](../../json/README.md), [toml](../../toml/README.md), [yaml](../../yaml/README.md),
[cbor](../../cbor/README.md) and [plist](../../plist/README.md), and the token of a JSON reader,
[json::token](../../json-token/README.md) — and that gives them, once, the questions of a value's kind and its
conversions to a boolean, an integer and a floating-point number. It works over two members of the class, its
[value_kind](../../value_kind.md)`()` and its own `as_string()`, the text of the value whatever its kind, and
over the number the class keeps where it keeps one.

A question asks of the kind, and a conversion converts. [is_int](is_int.md)`()` is `true` of a number whose value
is a whole number an `int64_t` holds, and never of a string: the string `"8080"` is no int. [as_int](as_int.md)`()`
gives an `optional<int64_t>`: the value where a conversion exists, as a C++ cast gives it and completed by a
number read from a string — `1.5` is 1, `"8080"` is 8080, `true` is 1 — and `nullopt` where none does: a string
that is no number, null, an array, a map, a member that is not there, a value past the type's range. The form with
a fallback is `as_int().value_or(fallback)`: `j["port"].as_int(80)` is 1 for `1.5`, 8080 for `"8080"`, and 80 for
`"abc"`, null and a member that is not there. So `if (auto port = j["port"].as_int())` asks whether a conversion
exists, not whether the value is 0. The text is the class's own [as_string](../../json/as_string.md)`()`, of every
kind; a read that takes a string node alone asks first, `j.is_string() ? j.as_string() : fallback`.

Go's `encoding/json` refuses `2.0` and `1e2` for an `int64` field; here they are `is_int()`, and `as_int()` gives 2
and 100: JSON's grammar does not tell `2.0` from `2`, and the question asks of the value the number has. Go's `any`
makes every number a `float64`; here an integer keeps its value exactly. `std` has no document value.

What each form gives, by the value — the same in every member, a string read in its format's grammar:

| Value | `is_bool` | `is_int` | `is_uint` | `is_double` | `is_string` | `as_bool()` | `as_int()` | `as_uint()` | `as_double()` |
|---|---|---|---|---|---|---|---|---|---|
| `true`, `false` | `true` | `false` | `false` | `false` | `false` | the value | 1, 0 | 1, 0 | 1, 0 |
| `1` | `false` | `true` | `true` | `true` | `false` | `true` | 1 | 1 | 1 |
| `-1` | `false` | `true` | `false` | `true` | `false` | `true` | -1 | `nullopt` | -1 |
| `2.0`, `1e2` | `false` | `true` | `true` | `true` | `false` | `true` | 2, 100 | 2, 100 | 2, 100 |
| `-0.0` | `false` | `true` | `true` | `true` | `false` | `false` | 0 | 0 | -0 |
| `1.5` | `false` | `false` | `false` | `true` | `false` | `true` | 1 | 1 | 1.5 |
| `1e30` | `false` | `false` | `false` | `true` | `false` | `true` | `nullopt` | `nullopt` | 1e30 |
| 2^64 − 1, `18446744073709551615` | `false` | `false` | `true` | `true` | `false` | `true` | `nullopt` | 2^64 − 1 | its nearest double, 2^64 |
| a whole number past 64 bits, `-9223372036854775809` | `false` | `false` | `false` | `true` | `false` | `true` | `nullopt` | `nullopt` | its nearest double, −2^63 |
| NaN, the infinities (cbor, plist, toml, yaml) | `false` | `false` | `false` | `true` | `false` | `true` | `nullopt` | `nullopt` | the value |
| the string `"8080"` | `false` | `false` | `false` | `false` | `true` | `true` | 8080 | 8080 | 8080 |
| the string `"2.5"` | `false` | `false` | `false` | `false` | `true` | `true` | 2 | 2 | 2.5 |
| the string `"0"` | `false` | `false` | `false` | `false` | `true` | `false` | 0 | 0 | 0 |
| the strings `"true"`, `"false"` | `false` | `false` | `false` | `false` | `true` | the value | `nullopt` | `nullopt` | `nullopt` |
| the strings `"abc"`, `" 8080"`, `""` | `false` | `false` | `false` | `false` | `true` | `nullopt` | `nullopt` | `nullopt` | `nullopt` |
| null, an array, a map, a member that is not there | `false` | `false` | `false` | `false` | `false` | `nullopt` | `nullopt` | `nullopt` | `nullopt` |
| bytes, a date, a tag, a UID | `false` | `false` | `false` | `false` | `false` | `nullopt` | `nullopt` | `nullopt` | `nullopt` |

What a member keeps of a number, and what a string is read as, is the format's:

| Class | A number kept as | A string read as a number |
|---|---|---|
| [json](../../json/README.md) | a word, an `int64_t`, an `uint64_t` or a double; its literal past 64 bits or with `keep_number_text` | JSON's grammar (RFC 8259): `"1e2"` is 100, `"0x1F"` and `"+1"` no number |
| [json::token](../../json-token/README.md) | its literal | JSON's grammar |
| [toml](../../toml/README.md) | its text as written | TOML's: `_` between digits, `0x`, `0o`, `0b`, `inf`, `nan` |
| [yaml](../../yaml/README.md) | its text as written | YAML 1.2's core schema: `0x`, `0o`, `.inf`, `.nan` |
| [cbor](../../cbor/README.md) | a word, an integer or a float | JSON's grammar |
| [plist](../../plist/README.md) | its value, an integer or a real | the XML form's: decimal or `0x` with a sign, a real, `nan`, `inf` |

## Rules

- **A question is the kind.** Outside numbers each kind answers `true` to one question alone: [is_bool](is_bool.md)
  a boolean, [is_string](is_string.md) a string. A number answers by its value: [is_int](is_int.md) a whole number
  an `int64_t` holds, [is_uint](is_uint.md) one an `uint64_t` holds, [is_double](is_double.md) one within a
  double's range, NaN and the infinities among them; `1` answers all three. A string, a boolean, null and a
  collection are no number to any of them, whatever their conversion gives.
- **The value a number has decides.** Where the number is kept as its text — a number of toml and yaml, a json
  literal past 64 bits or kept by `keep_number_text` — the value the text writes decides, not its double: a
  fraction whose nearest double is whole (`9007199254740993.5`, `0.99999999999999999`, `1e-400`) is no int, and
  `18446744073709551615.0` is the `uint64_t` 2^64 − 1 though its double is 2^64. A number kept as a double — a json
  literal with a fraction or an exponent, a cbor float, a property list's real — is that double: the json literal
  `9007199254740993.5` is the whole double 9007199254740994, `is_int()`. A json literal past a double's range kept
  as its text (`1e400`) is no double: `is_double()` is `false` and `as_double()` `nullopt`; a TOML or YAML float
  past the range is the infinity of its sign.
- **A conversion exists or it does not.** [as_bool](as_bool.md), [as_int](as_int.md), [as_uint](as_uint.md) and
  [as_double](as_double.md) give the value as a C++ cast gives it where the cast is defined: a floating-point number
  truncated toward zero (`-2.7` is -2), a boolean 1 or 0, a number not 0 `true` (NaN too), a string that is a whole
  number of the format's grammar its number, a string `"true"` or `"false"` its value as a boolean. They give
  `nullopt` where the value lies past the type's range (2^63 as an `int64_t`, `-1` as an `uint64_t`, a whole
  number past 64 bits as either), for the strings `"true"` and `"false"` as a number, for any other string that is
  no number, for null, a collection, a member that is not there and a kind of the format's own. A fraction with
  more digits than a double keeps, of a text, is converted as its nearest double: `"9223372036854775807.5"` is
  `nullopt` as an `int64_t` (its double 2^63 is past the range) and 2^63 as an `uint64_t`.
- **The fallback is `value_or`.** `as_x(fallback)` is `as_x().value_or(fallback)`: the fallback where no
  conversion exists, never where one exists and the value is only not whole or not the kind.
- **The text is the class's.** `as_string()` is the class's own and gives the text of every kind, with no
  `optional`; the provider adds no form of it. A read of a string node alone is
  `j.is_string() ? j.as_string() : fallback`.
- **The class's own form wins.** A class with its own `is_string()` (json, toml, yaml) hides the provider's; it
  means the same. A class without `size()` (json::token) has no [empty](empty.md).
- **Nothing thrown.** Every question and every conversion is `noexcept`.
- **An empty base.** The value keeps its size, its layout and its manners. The default constructor is public, the
  copy constructor and the assignment protected: the provider is never copied apart from its class.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## How it works

Every form is inline in the provider's header, a static call of the class's own members, and a conversion returns
an `optional` of two words, in registers. A question or a conversion of a number or a boolean reads what the
class keeps: json and cbor the node's word and a property list its kept value, constant and allocating nothing;
toml and yaml a number's kept text, linear in its length, a float's through a copy of it without its separators,
one allocation past 22 characters; a json::token its literal, linear in its length. A question of any other kind
reads the kind alone, constant. A conversion of a string reads its characters as a number of the format's grammar,
in place, linear in their length, but for the copy a float of toml and yaml takes; the string's handle is copied,
one word. Where the double of a decimal text is a whole number — a number of toml and yaml, a string of toml, yaml and
a property list — the text is read again to tell an integer from a fraction that rounds to one, linear in its
length. A question and its conversion each read the
value again: a program that wants the value asks the conversion once, `if (auto v = j.as_int())`.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The value that derives the provider and names itself as the argument (`class json : public mixin::document_ops<json>`); it gives `value_kind()` and `as_string()`, checked by the provider's constructor. |

## Member functions

#### Observers

| Function | Description |
|---|---|
| [is_bool](is_bool.md) | checks whether the value is a boolean |
| [is_int](is_int.md) | checks whether the value is a number, a whole number an `int64_t` holds |
| [is_uint](is_uint.md) | checks whether the value is a number, a whole number an `uint64_t` holds |
| [is_double](is_double.md) | checks whether the value is a number within a double's range |
| [is_string](is_string.md) | checks whether the value is a string |

#### Conversions

| Function | Description |
|---|---|
| [as_bool](as_bool.md) | the value as a boolean where a conversion exists, or a fallback |
| [as_int](as_int.md) | the value as an `int64_t` where a conversion exists, or a fallback |
| [as_uint](as_uint.md) | the value as an `uint64_t` where a conversion exists, or a fallback |
| [as_double](as_double.md) | the value as a `double` where a conversion exists, or a fallback |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether the value has no elements and no members |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

// A value of the program: a setting given as text on the command line, null where it was not given.
// The class gives value_kind() and as_string(); the provider the questions and the conversions.
class setting
    : public encoding::mixin::document_ops<setting> {
public:
    setting() = default;
    explicit setting(const string& text) : _text(text), _given(true) {}

    encoding::value_kind value_kind() const noexcept {
        return _given ? encoding::value_kind::string : encoding::value_kind::null;
    }

    string as_string() const {
        return _text;
    }

private:
    string _text;
    bool _given = false;
};

// a port written as a number, as a fraction, as a word, or not at all
void show(const setting& port) {
    string text = port.is_string() ? port.as_string() : string("-");
    println("{:<7} {:<5} {:>7} {:>5}", text, port.is_int(), port.as_int(), port.as_int(80));
}

int main() {
    show(setting("8080"));
    show(setting("8080.5"));
    show(setting("http"));
    show(setting());
    if (auto port = setting("0").as_int()) {
        println("given: {}", *port);
    }
}
```

Output:

```text
8080    false    8080  8080
8080.5  false    8080  8080
http    false nullopt    80
-       false nullopt    80
given: 0
```

## See also

- [family::document](../../family/document.md): the family, its contract and its members
- [req::declares](../../../core/req/declares.md): the concept a function and a test ask a member with
- [value_kind](../../value_kind.md): the kind of a value in the names every format shares
- [mixin::file_format](../file_format/README.md): the same values kept in a file
- [the mixins of encoding](../README.md)
