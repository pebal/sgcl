[sgcl](../../README.md) › [txt](../README.md) › [regex](README.md)

# sgcl::txt::regex::all

```cpp
regex_matches all(const string& text) const;          // (1)
regex_matches all(const string_slice& text) const;    // (2)
```

Returns every match of the pattern in the text, one after another and never overlapping, as a range of the library
([regex_matches](../regex_matches/README.md)): decided as it is walked rather than gathered into a container first, like
[words](../words/README.md) and [graphemes](../graphemes/README.md). Python's `re.finditer`, Go's `FindAllStringSubmatchIndex`.

1. The text is a [string](../../core/string/README.md), taken whole as a slice of itself and walked as (2) walks it:
   the same object, nothing copied. A literal, a pointer up to its NUL, a `std::string` or a text with only an
   `as_string()` comes here as a string made once at the call, which the range holds; a `std::string_view` comes as
   the copy the call spells, `string(view)`.
2. The text is a [slice](../../core/slice/README.md), as [find](find.md) takes it, and the range holds it with the
   object the characters lie in, nothing copied.

- (1–2) A range made of a temporary text may be walked after the statement that made it. A text of
  [family::text](../../core/family/text.md) with an `as_slice()` of its own converts to both and makes the call
  ambiguous: it is written `re.all(x.as_slice())`.

The next match is looked for from the end of the last. A match of no width — what `x*` or `\b` finds — moves the
search on by one code point, or the walk would stand still.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 |

## Return value

The range of the matches.

## Complexity

Constant: nothing is searched until the range is walked. A walk is a search a match, each from where the last one
ended: linear in the length of the text times the length of the pattern when the matches end where the searches stop,
quadratic in the length of the text at worst ([Complexity](README.md#complexity)).

## Exceptions

`std::logic_error` on an empty regex (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::regex tag("#(\\w+)");
    for (const auto& m : tag.all("#zima w #Zakopanem, #góry")) {
        print("{}@{} ", m[1], m.begin_at());
    }
    println();
    for (const auto& m : txt::regex("x*").all("aż")) {
        print("[{}-{}]", m.begin_at(), m.end_at());
    }
    println();
}
```

Output:

```text
zima@0 Zakopanem@8 góry@20 
[0-0][1-1][3-3]
```

## See also

- [regex_matches](../regex_matches/README.md): the range
- [find](find.md): the first match
- [count](count.md): the number of matches
- [sgcl::txt::regex](README.md)
