[sgcl](../../README.md) › [txt](../README.md) › [regex](README.md)

# sgcl::txt::regex::group_index

```cpp
optional<size_t> group_index(string_view name) const;
```

Returns the number of the group of that name, `(?<name> )` or `(?P<name> )`: groups are numbered by their opening
parenthesis, from 1, named or not.

The name is only read, so it is taken as a [string_view](../../core/aliases.md), the standard's view, and read where
it lies: a string or a piece of one, a `std::string`, a literal, a `char*` or a `const char*`, each up to its NUL. A
null pointer and an array without a NUL are not texts here, as for `std::string_view`. A string or a slice passed
costs no barrier at the call: its data and size are read.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name of the group |

## Return value

The number of the group, or an empty `optional` when the pattern has no group of that name.

## Complexity

Linear in the number of named groups.

## Exceptions

`std::logic_error` on an empty regex (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::regex date("(\\d{2})\\.(?<m>\\d{2})\\.(?P<y>\\d{4})");
    println("{} {} {}", *date.group_index("m"), *date.group_index("y"),
            date.group_index("d").has_value());
}
```

Output:

```text
2 3 false
```

## See also

- [group_count](group_count.md): the number of groups
- [match::group](../match/group.md): a group by number or by name
- [sgcl::txt::regex](README.md)
