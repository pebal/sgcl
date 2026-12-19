[sgcl](../../README.md) › [txt](../README.md) › [regex_set](README.md)

# sgcl::txt::regex_set::contains

```cpp
bool contains(string_view text) const noexcept;
```

Whether any of the patterns has a match in the text: `!matches(text).empty()`, the walk ending at the first match of
any pattern. A filter of words asks this.

The text is any text, as [matches](matches.md) takes it.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 |

## Return value

`true` when a pattern matches.

## Complexity

Linear in the length of the text times the length of all the patterns' programs, less where a match ends it early.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::regex_set banned{"(?i)\\bspam\\b", "(?i)\\bscam\\b"};
    println("{} {}", banned.contains("Buy SPAM now"), banned.contains("spammer"));
}
```

Output:

```text
true false
```

## See also

- [matches](matches.md): which patterns
- [sgcl::txt::regex_set](README.md)
