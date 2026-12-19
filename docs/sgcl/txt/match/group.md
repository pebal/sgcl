[sgcl](../../README.md) › [txt](../README.md) › [match](README.md)

# sgcl::txt::match::group

```cpp
optional<string_slice> group(size_t n) const noexcept;            // (1)
optional<string_slice> group(string_view name) const noexcept;    // (2)
```

Returns what a group matched, as a slice of the text. A group that took no part in the match is nothing, which an
empty group is not: in `(a)|(b)` over `"b"` group one took no part, and in `(a?)b` over `"b"` group one matched and
is empty.

1. The group of number `n`, counted from 1 by the opening parenthesis; `0` is the whole match, [text](text.md).
2. The group of that name, `(?<name> )` or `(?P<name> )`. The name is only read, so it is taken as a
   [string_view](../../core/aliases.md), the standard's view: a string, a `std::string`, a literal or a pointer up
   to its NUL.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the number of the group; `0` for the whole match |
| `name` | the name of the group |

## Return value

The bytes the group matched, or an empty `optional` when the group took no part in the match, or the pattern has
no group of that number or name.

## Complexity

- (1) Constant.
- (2) Linear in the number of named groups.

## Exceptions

None.

## Notes

An empty group, like a group with bytes, is a slice of the text at its place holding the text's object:
`g->data() - m.subject().data()` is its position (an empty text has no object to hold). An empty piece cut from a
slice has neither ([slice::subslice](../../core/slice/subslice.md)).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::regex either("(a)|(b)");
    auto m = either.find("b");
    println("{} {}", m->group(1).has_value(), *m->group(2));

    auto e = txt::regex("(?<opt>a?)b").find("b");
    println("{} [{}]", e->group("opt").has_value(), *e->group("opt"));
    println("{}", e->group("other").has_value());
}
```

Output:

```text
false b
true []
false
```

## See also

- [operator[]](operator_at.md): a group that took no part reads as empty
- [group_count](group_count.md): the number of groups
- [regex::group_index](../regex/group_index.md): the number of a name
- [sgcl::txt::match](README.md)
