[sgcl](../../README.md) › [txt](../README.md) › [searcher](README.md)

# sgcl::txt::searcher::count

```cpp
size_t count(string_view text) const;
```

Counts the occurrences of the pattern in the text that do not overlap, left to right: the next is looked for past
the end of the last, so `aa` occurs twice in `aaaa`, not three times. An empty pattern counts none.

The text is any text, as [find](find.md) takes it, read where it lies.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text to search |

## Return value

The number of occurrences that do not overlap.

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
    println("{}", txt::searcher("aa").count("aaaa"));
    println("{}", txt::searcher("kot").count("kot, kotek, kotka"));
    println("{}", txt::searcher("").count("abc"));
    string line = "kot, kotek, kotka";
    println("{}", txt::searcher("kot").count(line.as_slice(4)));  // a piece of a text
}
```

Output:

```text
2
3
0
2
```

## See also

- [find](find.md): the first occurrence
- [sgcl::txt::searcher](README.md)
