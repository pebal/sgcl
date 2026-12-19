[sgcl](../../README.md) › [txt](../README.md) › [searcher](README.md)

# sgcl::txt::searcher::contains

```cpp
bool contains(string_view text) const;
```

Checks whether the pattern occurs in the text, `find(text) != npos`.

The text is any text, as [find](find.md) takes it. `searcher` declares its own `contains`, beside the one
[mixin::matcher](../mixin/matcher/contains.md) carries for the patterns whose `find` answers with an `optional`.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text to search |

## Return value

`true` when the pattern occurs in the text, `false` otherwise; `true` for an empty pattern.

## Complexity

About *n/m* steps on ordinary text, *n* the length of the text and *m* the length of the pattern; *n·m* at worst.

## Exceptions

`std::logic_error` on an empty searcher (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::searcher secret("password=");
    for (const char* line : {"user=jan", "password=hunter2", "mode=ro"}) {
        print("{} ", secret.contains(line));
    }
    println();
}
```

Output:

```text
false true false 
```

## See also

- [find](find.md): the position of the first occurrence
- [sgcl::txt::searcher](README.md)
