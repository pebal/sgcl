[sgcl](../../README.md) › [txt](../README.md) › [fuzzy_pattern](README.md)

# sgcl::txt::fuzzy_pattern::fuzzy_pattern

```cpp
fuzzy_pattern() noexcept;                                                               // (1)
explicit fuzzy_pattern(const string& pattern, const fuzzy_options& o = {}) noexcept;    // (2)
```

1. An empty handle, which holds no pattern: `!p`. `operator bool` and `==` work on it, and every other operation
   throws `std::logic_error` at the call; it is given a pattern by an assignment. It is not the empty pattern (2) of
   `""`, which scores 0 in any text.
2. Prepares the pattern once, for the texts it is asked of: its code points as they are compared, and whether it is
   matched with case, which with smart case it is when it has a capital letter.

## Parameters

| Parameter | Description |
|---|---|
| `pattern` | the pattern, UTF-8 |
| `o` | how characters are compared ([fuzzy_options](../fuzzy_options.md)) |

## Complexity

- (1) Constant.
- (2) Linear in the length of the pattern.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::fuzzy_pattern lower("doc");
    txt::fuzzy_pattern upper("Doc");
    println("{} {}", lower.score("README.DOC").has_value(), upper.score("README.DOC").has_value());
}
```

Output:

```text
true false
```

## See also

- [fuzzy_options](../fuzzy_options.md)
- [sgcl::txt::fuzzy_pattern](README.md)
