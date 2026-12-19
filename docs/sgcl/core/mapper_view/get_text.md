[sgcl](../../README.md) › [core](../README.md) › [mapper_view](README.md)

# sgcl::mapper_view\<T\>::get_text

```cpp
expected<string, mapper_error> get_text(const T& object, size_t i) const;            // (1)
expected<string, mapper_error> get_text(const T& object, string_view name) const;    // (2)
string get_text(const T& object) const;                                              // (3)
```

Returns a value as a text, by the rules CSV and the binding of an HTTP form follow: a `bool` `true` or `false`, a
number its shortest digits (`NaN`, `+Inf`, `-Inf`), a string as it is, an enum by its entry's names or else its
number, a type with `to_text` its text, an empty optional or a null pointer an empty text. A record is its value
form: its view's unnamed entry, a conversion operator to `string` or `std::string`, else the name of its type
(`geo::point`). A container and a variant have none.

1. The entry of index `i`.
2. The entry of a name, read as a [string_view](../aliases.md), which every text converts to; no string is made
   for the search.
3. The object itself, as one value: the view's value form, else the rules above for `T`.

## Parameters

| Parameter | Description |
|---|---|
| `object` | the object read |
| `i` | the entry's index |
| `name` | the entry's name |

## Return value

(1–2) The text, or a [mapper_error](../mapper_error/README.md): `unknown_field`, `write_only`, `no_text` for a
container or a variant, `type_mismatch` for an enum's value past its names. (3) The text.

## Complexity

Linear in the text made, and what the getter costs.

## Exceptions

What the getter throws.

## Notes

A record's type name is the same on every compiler: the namespaces as written, without the standard library's
inline ones (`std::__1`) and without MSVC's `class` and `struct`. A string's `hash()` is seeded per process:
fine for grouping inside one, not for a text kept between processes.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mapper.h>
#include <sgcl/io.h>

using namespace sgcl;

enum class level { low, high };

namespace geo {
    struct point {
        double x = 0;
        double y = 0;
    };
}

struct alert {
    level severity = level::high;
    double ratio = 0.1;
    optional<int> code;
    geo::point at;

    void describe(field_list& f) {
        f.add("severity", severity).names({"low", "high"});
        f.add("ratio", ratio);
        f.add("code", code);
        f.add("at", at);
    }
};

int main() {
    mapper_view<alert> view;
    alert a;
    for (size_t i : range(view.size())) {
        println("{}=[{}]", view.name(i), view.get_text(a, i).value());
    }
    auto as_id = mapper_view<alert>([](const alert& x) { return x.ratio * 100; });
    println(as_id.get_text(a));
}
```

Output:

```text
severity=[high]
ratio=[0.1]
code=[]
at=[geo::point]
10
```

## See also

- [get](get.md): the value as a `V`
- [mapper::set_text](../mapper/set_text.md): the other way
- [sgcl::mapper_view](README.md)
