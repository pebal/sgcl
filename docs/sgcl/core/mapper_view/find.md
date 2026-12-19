[sgcl](../../README.md) › [core](../README.md) › [mapper_view](README.md)

# sgcl::mapper_view\<T\>::find

```cpp
optional<size_t> find(string_view name) const noexcept;         // (1)
template<size_t N>
optional<size_t> find(const char (&name)[N]) const noexcept;    // (2)
```

Returns the index of the entry named `name`, or `nullopt`. A name is found once and the index used after: the
forms of [get](get.md), [get_text](get_text.md) and a mapper's `set` by index pass the search. The view's index
of its names makes the search a hash for a view of eight entries or more, a walk of the entries below that.

1. A name read as a [string_view](../aliases.md), which every text converts to — a string, a text slice, a
   `std::string`, a pointer — with no string made.
2. A literal, an array of `char`, read up to its first NUL or its end, never past it.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the entry's name, case-sensitive |

## Return value

The entry's index, or `nullopt` when the view has no entry of that name.

## Complexity

Constant on average for eight entries or more; linear in the entries below that.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mapper.h>
#include <sgcl/io.h>

using namespace sgcl;

struct user {
    int64_t id = 0;
    string name;

    void describe(field_list& f) {
        f.add("id", id);
        f.add("name", name);
    }
};

int main() {
    mapper_view<user> view;
    auto i = view.find("name");
    println("{}", i.has_value() ? *i : 99);
    println("{}", view.find("email").has_value());
    user u{1, "Ala"};
    println(view.get_text(u, *i).value());
}
```

Output:

```text
1
false
Ala
```

## See also

- [name](name.md): the name of an index
- [get](get.md), [get_text](get_text.md): a value by the index found
- [sgcl::mapper_view](README.md)
