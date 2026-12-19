[sgcl](../../README.md) › [txt](../README.md) › [collated_text](README.md)

# sgcl::txt::collated_text::collated_text

```cpp
collated_text() noexcept = default;                                // (1)
collated_text(const collator& by, const string& text) noexcept;    // (2)
```

Weighs a text once by a collator, keeping a copy of the collator and the text.

1. An empty text, of the root collator.
2. The text, held as the string it is, with no copy at any size.

Any other text converts to a string at the call: a piece of a string or another slice is copied, so that what is kept is
the piece and not the text behind it (the positions the answers give are the piece's own), while a slice of the whole of
a string is that string's object again, at any length; a literal or another array of `char` is read up to its first NUL
or its end, never past it, a `char*` or a `const char*` up to its NUL (a null pointer the empty text); a `std::string`
is copied; a `std::string_view` does not convert by itself and comes as the copy the call spells, `string(view)`.

## Parameters

| Parameter | Description |
|---|---|
| `by` | the collator whose equality the searches count by |
| `text` | the text, UTF-8 |

## Complexity

- (1) Constant.
- (2) Linear in the length of the text.

## Exceptions

None. A text converted to a string at the call throws `length_error` there, before the constructor runs, when it is
longer than 4294967295 bytes, the most a [string](../../core/string/README.md) holds.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::collator primary{txt::strength::primary};
    string line = "id=7; Résumé: tak";
    txt::collated_text piece(primary, line.as_slice(6));
    println("[{}] {}", piece.text(), piece.find("resume")->at);
}
```

Output:

```text
[Résumé: tak] 0
```

## See also

- [searcher](searcher.md): a pattern weighed the same way
- [sgcl::txt::collated_text](README.md)
