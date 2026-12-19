[sgcl](../../README.md) › [txt](../README.md) › [multi_searcher](README.md)

# sgcl::txt::multi_searcher::count

```cpp
size_t count(string_view text) const noexcept;
```

The number of the occurrences [all](all.md) gives, with nothing made for them.

The text is any text, as [find](find.md) takes it.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, bytes (UTF-8 found in UTF-8 starts on a character) |

## Return value

The number of occurrences that do not overlap.

## Complexity

As [all](all.md).

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::multi_searcher bad{"kurde", "cholera"};
    println(bad.count("cholera, kurde, cholera!"));
}
```

Output:

```text
3
```

## See also

- [all](all.md)
- [sgcl::txt::multi_searcher](README.md)
