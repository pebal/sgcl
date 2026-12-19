[sgcl](../../README.md) › [txt](../README.md) › [replacer](README.md)

# sgcl::txt::replacer::replacer

```cpp
explicit replacer(const vector<pair<string, string>>& pairs) noexcept;    // (1)
replacer(std::initializer_list<pair<string, string>> pairs) noexcept;     // (2)
```

Builds the replacer of the pairs, each a text and what replaces it, in their order of preference.

1. The pairs as a vector.
2. The pairs as a list, `replacer r{{"&", "&amp;"}, {"<", "&lt;"}}`.

A list of none leaves every text as it is.

## Parameters

| Parameter | Description |
|---|---|
| `pairs` | the texts and their replacements |

## Complexity

As the [multi_searcher](../multi_searcher/multi_searcher.md)'s.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    vector<pair<string, string>> pairs = {{"{name}", "Ola"}, {"{city}", "Kraków"}};
    txt::replacer fill(pairs);
    println(fill.replace("{name} z {city}"));
}
```

Output:

```text
Ola z Kraków
```

## See also

- [replace](replace.md)
- [sgcl::txt::replacer](README.md)
