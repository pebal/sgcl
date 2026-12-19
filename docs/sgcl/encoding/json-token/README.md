[sgcl](../../README.md) › [encoding](../README.md) › [json](../json/README.md)

# sgcl::encoding::json::token

```cpp
#include <sgcl/encoding/json.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class json {
    public:
        class token;
    };

    class json::token
    : public mixin::document_ops<json::token> {
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::json::token` is a token of a [json::reader](../json-reader/README.md), what its
[next](../json-reader/next.md) returns: its [kind](../json-token-kind.md) and its text. The text of a key or of a
string is its characters with the escapes decoded; of a number, its literal as the input wrote it (`1.50e+2`); of
a boolean or null, `true`, `false` or `null`; of a bracket, the bracket. A number is read from its literal only
when it is asked for, as the type the program asks for (`as_int`, `as_uint`, `as_double`), so a literal that no
`double` holds loses nothing on the way.

The questions and the conversions are those of every value of a tree format, from
[mixin::document_ops](../mixin/document_ops/README.md): the question of the kind, `t.is_int()` (a string token
`"7"` is no int), the value where a conversion exists, `t.as_int()`, an `optional` (`"7"` gives 7, `1.5` gives 1),
and the value or a fallback, `t.as_int(0)`, over the token's [value_kind](value_kind.md) and its
[as_string](as_string.md). The token declares no family: it is a piece of a text, not a tree, and its text is the
reader's.

It is Go's v2 `jsontext.Token`, and what v1's `json.Token` is (a `Delim`, a `bool`, a `float64`, a `Number`, a
`string` or `nil`) with the key told apart from a string.

## Rules

- **The text is a slice of the reader's memory**: the token holds that memory, but the reader writes over it — the
  block of a stream is reused, and a string with escapes is decoded into a scratch block that the next one is
  decoded into. A text kept past the reader's next call is copied, `string(t.text())`.
- A token is copied as a slice is, sharing its text.
- **The conversions read the text.** `as_int()` gives the value where a conversion exists, as a C++ cast of it:
  `1.5` is 1, `true` 1, a string token read as a number in JSON's grammar (`"7"` is 7); `nullopt` for a bracket,
  null, a string that is no number and a number past the range. The question, `is_int()`, asks of the kind: a
  number token whose value is a whole number an `int64_t` holds (`1e2` is, the string `"7"` is not). `as_int(0)`
  is `as_int().value_or(0)` ([the kinds and their conversions](../mixin/document_ops/README.md)).

### From code written for Go

| With Go | With sgcl::encoding |
|---|---|
| v2 `jsontext.Token`, v1 `json.Token` | `json::token`: the kind and the text |
| v2 `Token.Kind()`; v1 a type switch on `Delim`, `bool`, `string`… | `type()`, a [kind](../json-token-kind.md), `key` apart from `string` |
| v2 `Token.String()` | `text()`: a string's characters decoded, a number's literal |
| v2 `Token.Bool()`, `Int()`, `Uint()`, `Float()` | `as_bool()`, `as_int()`, `as_uint()`, `as_double()`: an `optional`, `nullopt` past the range where Go saturates and of another kind where Go fails; `is_int()` and the others ask of the kind, `as_int(0)` a fallback where no conversion exists |

## Member types

| Type | Definition |
|---|---|
| `kind` | [json::token::kind](../json-token-kind.md): what a token is |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](json-token.md) | constructs a null token |

#### Observers

| Function | Description |
|---|---|
| [type](type.md) | the kind of the token |
| [value_kind](value_kind.md) | the kind in the names every tree format shares |
| [text](text.md) | the text of the token |

#### Conversions

| Function | Description |
|---|---|
| [as_string](as_string.md) | the text of the token, copied |

#### From encoding::mixin::document_ops

The questions of the kind and the conversions, the same in every value of a tree format of the module
([mixin::document_ops](../mixin/document_ops/README.md)).

| Function | Description |
|---|---|
| [is_bool](../mixin/document_ops/is_bool.md) | checks whether the token is a boolean |
| [is_int](../mixin/document_ops/is_int.md) | checks whether the token is a number, a whole number an `int64_t` holds |
| [is_uint](../mixin/document_ops/is_uint.md) | checks whether the token is a number, a whole number an `uint64_t` holds |
| [is_double](../mixin/document_ops/is_double.md) | checks whether the token is a number within a double's range |
| [is_string](../mixin/document_ops/is_string.md) | checks whether the token is a key or a string |
| [as_bool](../mixin/document_ops/as_bool.md) | the token as a boolean where a conversion exists, or a fallback |
| [as_int](../mixin/document_ops/as_int.md) | the token as an `int64_t` where a conversion exists, or a fallback |
| [as_uint](../mixin/document_ops/as_uint.md) | the token as an `uint64_t` where a conversion exists, or a fallback |
| [as_double](../mixin/document_ops/as_double.md) | the token as a `double` where a conversion exists, or a fallback |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::json::reader r(string(R"({"id": 18446744073709551615, "ratio": 1.5e1, "on": true})"));
    while (auto t = r.next()) {
        switch (t->type()) {
            case encoding::json::token::kind::key:
                print("{}: ", t->text());
                break;
            case encoding::json::token::kind::number:
                println("{} {} {}", t->is_int(), t->as_uint(0), t->as_double(0));
                break;
            case encoding::json::token::kind::boolean:
                println("{}", t->as_bool(false));
                break;
            default:
                break;
        }
    }
}
```

Output:

```text
id: false 18446744073709551615 18446744073709551616
ratio: true 15 15
on: true
```

## See also

- [json::reader](../json-reader/README.md): what reads the tokens
- [json::token::kind](../json-token-kind.md): the kinds
- [mixin::document_ops](../mixin/document_ops/README.md): the conversions
- [sgcl::encoding::json](../json/README.md)
