[sgcl](../../README.md) › [core](../README.md) › [mapper_view](README.md)

# sgcl::mapper_view\<T\>::get

```cpp
template<class V>
expected<V, mapper_error> get(const T& object, size_t i) const;            // (1)
template<class V>
expected<V, mapper_error> get(const T& object, string_view name) const;    // (2)
```

Returns the value of an entry of `object` as a `V`: the member read in place, or what the entry's getter gives.
`V` is the entry's type; for a number entry (an integer, a floating-point number, an enum by its value) any
arithmetic `V`, converted with its range checked — `get<int>` of an `int64_t` entry, `get<double>` of an `int`. A
floating-point value is an integer only when it has no fraction.

1. The entry of index `i` (from [find](find.md), or the view's order).
2. The entry of a name, read as a [string_view](../aliases.md), which every text converts to; no string is made
   for the search.

## Parameters

| Parameter | Description |
|---|---|
| `object` | the object read |
| `i` | the entry's index |
| `name` | the entry's name |

## Return value

The value, or a [mapper_error](../mapper_error/README.md): `unknown_field` for no such entry, `write_only` for an
entry without a getter, `type_mismatch` for a `V` of another type (or a number with a fraction for an integer),
`out_of_range` for a number `V` cannot hold.

## Complexity

(1) Constant, and what the getter costs. (2) The same after the search of [find](find.md).

## Exceptions

What the getter throws, or the copy of `V`; the object and the view are left as they were.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mapper.h>
#include <sgcl/io.h>

using namespace sgcl;

struct reading {
    int64_t micros = 0;
    double celsius = 0;

    void describe(field_list& f) {
        f.add("micros", micros);
        f.add("celsius", celsius);
    }
};

int main() {
    mapper_view<reading> view;
    reading r{5'000'000'000, 21.5};
    println("{}", view.get<int64_t>(r, "micros").value());
    println("{}", view.get<double>(r, "celsius").value());
    println(view.get<int32_t>(r, "micros").error().message());
    println(view.get<int>(r, "celsius").error().message());
    println(view.get<string>(r, "celsius").error().message());
}
```

Output:

```text
5000000000
21.5
micros: out of the entry's range
celsius: not a value of the entry's type
celsius: not a value of the entry's type
```

## See also

- [get_text](get_text.md): the value as a text
- [mapper::set](../mapper/set.md): the other way
- [sgcl::mapper_view](README.md)
