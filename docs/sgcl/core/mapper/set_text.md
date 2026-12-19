[sgcl](../../README.md) › [core](../README.md) › [mapper](README.md)

# sgcl::mapper\<T\>::set_text

```cpp
expected<void, mapper_error> set_text(T& object, size_t i, string_view text) const;            // (1)
expected<void, mapper_error> set_text(T& object, string_view name, string_view text) const;    // (2)
```

Sets an entry from its text, by the rules CSV and the binding of an HTTP form follow: a `bool` from `true`,
`false`, `1`, `0`, `t`, `f`, `TRUE`, `FALSE`, `True` or `False`; a number from its decimal literal (JSON's grammar,
`NaN` and the infinities for a floating-point one); a string as it is; an enum by its entry's names or its number;
a type with `from_text` through it; an optional or a pointer reset by an empty text. A record through its view's
value form.

1. The entry of index `i`.
2. The entry of a name, read as a [string_view](../aliases.md), which every text converts to; no string is made
   for the search.

The text is read for the call, as a `string_view` too: a string of the value is made only where the entry's type
keeps one.

What a type's own `from_text` returns is assigned into the entry's place straight after it, with no test between them:
a `from_text` that empties, moves or frees what holds that place (the optional the value lies in, the object itself,
through state the program keeps) has its result assigned to a place that is gone, so it must not do it (DESIGN 1511).

## Parameters

| Parameter | Description |
|---|---|
| `object` | the object written |
| `i` | the entry's index |
| `name` | the entry's name |
| `text` | the value's text |

## Return value

Nothing, or a [mapper_error](../mapper_error/README.md): `unknown_field`, `read_only`, `type_mismatch` for a text that
is no value of the entry's type, `out_of_range` for a number it cannot hold, `no_text` for a container, a variant
or a record without a value form, `refused`.

## Complexity

Linear in the text, and what the setter costs.

## Exceptions

What the setter throws.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mapper.h>
#include <sgcl/io.h>

using namespace sgcl;

enum class color { red, green };

struct options {
    bool verbose = false;
    uint8_t level = 0;
    color theme = color::red;
    optional<int> limit = 5;

    void describe(field_list& f) {
        f.add("verbose", verbose);
        f.add("level", level);
        f.add("theme", theme).names({"red", "green"});
        f.add("limit", limit);
    }
};

int main() {
    mapper<options> m;
    options o;
    println("{}", m.set_text(o, "verbose", "1").has_value());
    println("{}", m.set_text(o, "theme", "green").has_value());
    println("{}", m.set_text(o, "limit", "").has_value());
    println(m.set_text(o, "level", "300").error().message());
    println(m.set_text(o, "level", " 3").error().message());
    println("{} {} {}", o.verbose, int(o.theme), o.limit.has_value());
}
```

Output:

```text
true
true
true
level: out of the entry's range
level: not a value of the entry's type
true 1 false
```

## See also

- [get_text](../mapper_view/get_text.md): the other way
- [set](set.md): from a value
- [sgcl::mapper](README.md)
