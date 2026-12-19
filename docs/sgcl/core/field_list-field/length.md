[sgcl](../../README.md) › [core](../README.md) › [field_list](../field_list/README.md) › [field](README.md)

# sgcl::field_list::field::length

```cpp
field& length(size_t min, size_t max = SIZE_MAX) noexcept;
```

A string of the field of at least `min` and at most `max` code points, a container of as many elements, a map of as
many entries; an optional's or a pointer's value when there is one. The constraint is checked where the value is read by JSON's typed reads ([json::parse\<T\>](../../encoding/json/parse.md),
[json::as\<T\>](../../encoding/json/as.md), the reader's `read<T>`), once the field is read: `invalid_value` at the value's place, with its path; and over a whole
value by [validate](../../encoding/validate.md). [json_schema::of](../../encoding/json_schema/of.md) writes it into the schema.

## Parameters

| Parameter | Description |
|---|---|
| `min` | the fewest, inclusive |
| `max` | the most, inclusive; no bound by default |

## Return value

This field, for the next option.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct post {
    string title;
    vector<string> tags;

    void describe(field_list& f) {
        f.add("title", title).length(1, 80);
        f.add("tags", tags).length(0, 3);
    }
};

int main() {
    println(encoding::json::parse<post>(R"({"title": "x", "tags": ["a", "b", "c", "d"]})").error().message());
}
```

Output:

```text
1:24 /tags: 4 elements, outside 0..3
```

## See also

- [min, max](min.md)
- [pattern](pattern.md)
- [validate](../../encoding/validate.md)
- [sgcl::field_list::field](README.md)
