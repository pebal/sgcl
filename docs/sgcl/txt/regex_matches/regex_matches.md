[sgcl](../../README.md) › [txt](../README.md) › [regex_matches](README.md)

# sgcl::txt::regex_matches::regex_matches

```cpp
regex_matches() noexcept = default;                          // (1)
regex_matches(const regex& re, const string& text);          // (2)
regex_matches(const regex& re, const string_slice& text);    // (3)
```

Constructs the range of the matches of a pattern in a text. [regex::all](../regex/all.md) is the usual way to
make one, and makes it the same way.

1. An empty range, of no pattern and no text.
2. The matches of `re` in a text that is a [string](../../core/string/README.md), taken whole as a slice of itself
   and held as (3) holds it: the same object, nothing copied. A literal, a pointer up to its NUL, a `std::string` or
   a text with only an `as_string()` comes here as a string made once at the call, which the range holds; a
   `std::string_view` comes as the copy the call spells, `string(view)`.
3. The matches of `re` in `text`; the range shares the compiled pattern and holds the text, a slice of a string or a
   piece of one with its object, nothing copied.

- (2–3) A text of [family::text](../../core/family/text.md) with an `as_slice()` of its own converts to both and
  makes the call ambiguous: it is written `txt::regex_matches(re, x.as_slice())`.

## Parameters

| Parameter | Description |
|---|---|
| `re` | the pattern |
| `text` | the text, UTF-8 |

## Complexity

- (1) Constant.
- (2–3) Constant: nothing is searched until the range is walked.

## Exceptions

- (2–3) `std::invalid_argument` ("sgcl::txt::regex_matches: an empty regex") when `re` is an empty regex
  (default-constructed); nothing is made.
- (1) None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::regex digits("\\d+");
    txt::regex_matches none;
    txt::regex_matches some(digits, "rok 2026, dzień 275");
    println("{} {}", none.empty(), some.count());
}
```

Output:

```text
true 2
```

## See also

- [regex::all](../regex/all.md): the same range from the pattern
- [sgcl::txt::regex_matches](README.md)
