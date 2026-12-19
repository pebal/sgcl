[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::literal_match

```cpp
#include <sgcl/txt/multi_search.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct literal_match {
        size_t pattern = 0;
        size_t begin = 0;
        size_t end = 0;

        friend constexpr bool operator==(const literal_match&, const literal_match&) noexcept = default;
    };
}
```

`sgcl::txt::literal_match` is an occurrence a [multi_searcher](multi_searcher/README.md) found: which of its patterns,
by the pattern's index, and where in the text, the bytes from `begin` to `end`. A plain value: it holds no text, so
the text it was found in is the caller's to keep.

## Member objects

| Field | Description |
|---|---|
| `pattern` | the index of the pattern among the searcher's |
| `begin` | the byte of the text where the occurrence starts |
| `end` | the byte past its last; `end - begin` is the pattern's length |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::multi_searcher s{"kot", "pies"};
    txt::literal_match m = *s.find("ala ma psa i kota");
    println("{} {} {}", m.pattern, m.begin, m.end);
    println(m == txt::literal_match{0, 13, 16});
}
```

Output:

```text
0 13 16
true
```

## See also

- [multi_searcher](multi_searcher/README.md)
- [sgcl::txt](README.md)
