[sgcl](../../README.md) › [txt](../README.md) › [regex](README.md)

# sgcl::txt::regex::find

```cpp
optional<match> find(const string& text, size_t from = 0) const;          // (1)
optional<match> find(const string_slice& text, size_t from = 0) const;    // (2)
```

Finds the first match that begins at or after the byte `from`: the leftmost one, and of those beginning there the
one the order of the pattern prefers — the first branch of an alternation, a greedy quantifier taking what it can, a
lazy one what it must.

1. The text is a [string](../../core/string/README.md), taken whole as a slice of itself and searched as (2) searches
   it: the same object, nothing copied. A literal, a pointer up to its NUL, a `std::string` or a text with only an
   `as_string()` comes here as a string made once at the call, which a match then holds; a `std::string_view` comes
   as the copy the call spells, `string(view)`.
2. The text is a [slice](../../core/slice/README.md), a string or a piece of one, and the match holds it with the
   object the characters lie in: nothing is copied, whether a match is found or not.

- (1–2) A text of [family::text](../../core/family/text.md) with an `as_slice()` of its own converts to both and makes
  the call ambiguous: it is written `re.find(x.as_slice())`.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 |
| `from` | the byte the search starts at; a byte inside a code point starts it at the next code point, since a match never begins inside one; past the end of the text there is no match |

## Return value

The [match](../match/README.md), or an empty `optional` when there is none at or after `from`.

## Complexity

Linear in the length of the text after `from` times the length of the pattern.

## Exceptions

`std::logic_error` on an empty regex (default-constructed).

## Notes

A match holds the text it was found in, so it outlives the string it came from and a match of a temporary string
is safe to keep, which a `std::smatch` over a `std::string_view` is not. A loop over every match is [all](all.md),
which keeps one machine for the whole walk.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::regex price("(\\d+),(\\d{2}) zł");
    string text = "chleb 4,50 zł, masło 7,99 zł";
    auto first = price.find(text);
    println("{} at {}", first->text(), first->begin_at());
    auto second = price.find(text, first->end_at());
    println("{} złotych {} groszy", (*second)[1], (*second)[2]);
    println("{}", price.find(text, second->end_at()).has_value());
}
```

Output:

```text
4,50 zł at 6
7 złotych 99 groszy
false
```

## See also

- [all](all.md): every match, as a range
- [contains](contains.md): whether there is a match
- [match](../match/README.md): what a match holds
- [sgcl::txt::regex](README.md)
