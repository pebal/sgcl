[sgcl](../../README.md) › [encoding](../README.md) › [json](../json/README.md) › [token](README.md)

# sgcl::encoding::json::token::as_string

```cpp
string as_string() const noexcept;
```

The text of the token whatever its kind, copied out of the reader's memory into a
[string](../../core/string/README.md) of its own: a key's or a string's characters with the escapes decoded, a
number's literal as the input wrote it (`1.50e+2`), `true` or `false`, a bracket; `""` for null. It is
[text](text.md) made to outlive the reader's next call, and the text the conversions of
[mixin::document_ops](../mixin/document_ops/README.md) read: `as_int()` of the string token `"7"` is 7, of the
number `1.5` 1, and of a bracket or null `nullopt`. A read that takes a key or a string alone, with a fallback for
every other token, asks first: `t->is_string() ? t->as_string() : fallback`.

## Parameters

None.

## Return value

The text, a new string.

## Complexity

Linear in the length of the text: one allocation.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::json::reader r(
        string(R"({"n": [42, 1e2, -3.0, 1.5, 9223372036854775808, "7", null]})"));
    while (auto t = r.next()) {
        println("{:<19} {:<5} {}", t->as_string(), t->is_string(), t->as_int(-1));
    }
}
```

Output:

```text
{                   false -1
n                   true  -1
[                   false -1
42                  false 42
1e2                 false 100
-3.0                false -3
1.5                 false 1
9223372036854775808 false -1
7                   true  7
                    false -1
]                   false -1
}                   false -1
```

## See also

- [text](text.md): the text as a slice of the reader's memory
- [value_kind](value_kind.md): the kind of the token
- [mixin::document_ops](../mixin/document_ops/README.md): the conversions
- [sgcl::encoding::json::token](README.md)
