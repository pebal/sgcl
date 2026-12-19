[sgcl](../../README.md) › [txt](../README.md) › [folded_text](README.md)

# sgcl::txt::folded_text::folded_text

```cpp
folded_text() noexcept;                                     // (1)
explicit folded_text(const string_slice& text) noexcept;    // (2)
```

Maps a text once: a `folded_text` folds it by the full folding, a `normalized_text` decomposes it and puts its
marks in canonical order. The constructors of `normalized_text` are the same.

1. An empty text: it answers as a text built from `""`.
2. The text, which the object holds, the positions slices of it: a slice of a string or a piece of one, with its
   object, nothing copied; a literal, a `std::string` or a `std::string_view` is copied into a `string` by the caller,
   `string("…")`.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 |

## Complexity

- (1) Constant.
- (2) Linear in the length of the text, for the mapping.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string line = "Grüße aus Köln";
    txt::folded_text folded(line);
    txt::normalized_text decomposed(line);
    println("{} bytes, {} folded code points, {} decomposed", line.size(), folded.size(),
            decomposed.size());
}
```

Output:

```text
17 bytes, 15 folded code points, 16 decomposed
```

## See also

- [size](size.md): the code points the text mapped to
- [sgcl::txt::folded_text, normalized_text](README.md)
