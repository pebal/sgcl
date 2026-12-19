[sgcl](../../README.md) › [core](../README.md) › [mapper](README.md)

# sgcl::mapper\<T\>::set

```cpp
template<class V>
expected<void, mapper_error> set(T& object, size_t i, const V& value) const;            // (1)
template<class V>
expected<void, mapper_error> set(T& object, string_view name, const V& value) const;    // (2)
```

Sets an entry of `object` from a `V`: the member in place, or the entry's setter given a value of its type. `V` is
the entry's type; for a number entry any arithmetic `V`, its range checked (a floating-point value set into an
integer only without a fraction).

1. The entry of index `i`.
2. The entry of a name, read as a [string_view](../aliases.md), which every text converts to; no string is made
   for the search.

## Parameters

| Parameter | Description |
|---|---|
| `object` | the object written |
| `i` | the entry's index |
| `name` | the entry's name |
| `value` | the value |

## Return value

Nothing, or a [mapper_error](../mapper_error/README.md): `unknown_field`, `read_only` for an entry without a setter,
`type_mismatch`, `out_of_range`, `refused` when the setter said no (its words in `detail()`).

## Complexity

(1) Constant, and what the setter costs. (2) The same after the search of [find](../mapper_view/find.md).

## Exceptions

What the setter throws, or the copy of `V`: the object is valid, the entry as the setter left it.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mapper.h>
#include <sgcl/io.h>

using namespace sgcl;

struct thermostat {
    double target = 20;
};

int main() {
    auto m = mapper<thermostat>({
        {"target",
         [](thermostat& t, double v) -> expected<void, string> {
             if (v < 5 || v > 30) {
                 return unexpected(string("outside 5..30"));
             }
             t.target = v;
             return {};
         },
         &thermostat::target},
    });
    thermostat t;
    println("{}", m.set(t, "target", 22).has_value());
    println(m.set(t, "target", 45).error().message());
    println(m.set(t, "mode", 1).error().message());
    println("{}", t.target);
}
```

Output:

```text
true
target: outside 5..30
mode: no such entry
22
```

## See also

- [set_text](set_text.md): from a text
- [make](make.md): a new object of one entry
- [get](../mapper_view/get.md): the other way
- [sgcl::mapper](README.md)
