[sgcl](../../README.md) › [txt](../README.md) › [fuzzy_pattern](README.md)

# sgcl::txt::fuzzy_pattern::rank

```cpp
vector<size_t> rank(span<const string> candidates) const;               // (1)
vector<size_t> rank(std::initializer_list<string> candidates) const;    // (2)
```

The indices of the candidates that match, the best first; of equal scores the shorter text first, then the earlier
index. A candidate that does not match is left out. What a palette shows under what is typed.

1. The candidates are only read: any contiguous strings, a [vector](../../core/vector/README.md), a
   [slice](../../core/slice/README.md), a [dynamic_array](../../core/dynamic_array/README.md) or an array on the
   stack.
2. A list written in the call, `p.rank({"Open File", "Close File"})`.

## Parameters

| Parameter | Description |
|---|---|
| `candidates` | the texts to choose from, only read |

## Return value

The indices of the matching candidates in order.

## Complexity

Linear in the length of each candidate times the length of the pattern, and the sort of those that match.

## Exceptions

`std::logic_error` on an empty handle (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    vector<string> commands = {"Open File", "Open Folder", "Close File", "Find in Files"};
    for (size_t i : txt::fuzzy_pattern("of").rank(commands)) {
        println(commands[i]);
    }
}
```

Output:

```text
Open File
Open Folder
Close File
```

## See also

- [score](score.md)
- [sgcl::txt::fuzzy_pattern](README.md)
