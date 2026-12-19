[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::replacer

```cpp
#include <sgcl/txt/multi_search.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class replacer;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::replacer` is pairs of a text and its replacement, applied in one pass over a text: Go's
`strings.NewReplacer`. The text is searched left to right by a [multi_searcher](../multi_searcher/README.md); at each
place the first pair listed whose text starts there wins, the rest of the text is copied, and what was put in is never
searched again, so `replacer{{"a", "b"}, {"b", "a"}}` swaps the two letters. It escapes text for HTML, a shell or a
format of one's own, puts the variables of a template in, and masks words. An empty text matches at every place: where
it wins, its replacement goes in and a text starting there is still replaced after it, as in Go, at each code point
here where Go goes byte by byte.

## Rules

- A handle of one word, shared by copying; nothing about it changes once it is built, and any number of threads use
  one at once.
- The texts are bytes: UTF-8 found in UTF-8 starts on a character.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](replacer.md) | builds the replacer of the pairs |
| [replace](replace.md) | the text with every replacement made |
| [size](size.md) | the number of pairs |

## Complexity

Building is the [multi_searcher](../multi_searcher/README.md)'s. [replace](replace.md) is linear in the length of the
text and of the result.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::replacer html{{"&", "&amp;"}, {"<", "&lt;"}, {">", "&gt;"}, {"\"", "&quot;"}};
    println(html.replace("<a href=\"?x&y\">"));
    txt::replacer swap{{"a", "b"}, {"b", "a"}};
    println(swap.replace("abba"));
}
```

Output:

```text
&lt;a href=&quot;?x&amp;y&quot;&gt;
baab
```

## See also

- [multi_searcher](../multi_searcher/README.md): the occurrences themselves
- [regex::replace](../regex/replace.md): patterns that are not literal
- [sgcl::txt](../README.md)
