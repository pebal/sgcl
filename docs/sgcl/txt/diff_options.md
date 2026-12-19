[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::diff_options

```cpp
#include <sgcl/txt/diff.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct diff_options {
        diff_algorithm algorithm = diff_algorithm::myers;
        bool ignore_whitespace = false;
        size_t max_cost = 0;
    };
}
```

`sgcl::txt::diff_options` is how [diff_lines](diff_lines.md), [diff_words](diff_words.md) and
[diff_chars](diff_chars.md) compare.

## Member objects

| Field | Description |
|---|---|
| `algorithm` | the [diff_algorithm](diff_algorithm.md); Myers by default |
| `ignore_whitespace` | units compared without their white space (`diff -w`): lines that differ only in spaces, tabs and line ends are equal, and so are runs of white space between words; `false` by default |
| `max_cost` | how far Myers' search for the shortest script goes in one part of the texts: past this many edits it cuts the part where its paths have reached furthest, as git's xdiff does, so that the script is still right but no longer always the shortest. `0`, the default, is git's own bound, the square root of the units of both texts and at least 256; besides it a call's searches together have a work budget of 64 a byte of the two texts and 2^20, whatever the unit, past which every part left is cut ([diff_lines](diff_lines.md)). `SIZE_MAX` searches to the end with no budget, always the shortest script, in O((N + M) · D). Patience takes it for the Myers it runs between its anchors |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto e = txt::diff_lines("int x;\n", "int  x ;\n", {.ignore_whitespace = true});
    println("{} {}", e.size(), e[0].kind == txt::diff_kind::equal);
    auto shortest = txt::diff_chars("kitten", "sitting", {.max_cost = SIZE_MAX});
    println("{}", shortest.size());
}
```

Output:

```text
1 true
7
```

## See also

- [diff_lines](diff_lines.md)
- [unified_options](unified_options.md)
- [sgcl::txt](README.md)
