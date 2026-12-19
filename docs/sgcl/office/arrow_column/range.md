[sgcl](../../README.md) › [office](../README.md) › [arrow_column](README.md)

# sgcl::office::arrow_column::range

```cpp
pair<uint64_t, uint64_t> range(uint64_t i) const;
```

Where row `i` of a list (`list`, `large_list`, `list_view`, `large_list_view`, `fixed_size_list`) or a map lies
among its child's items: the first and one past the last. A batch read without
[arrow_read_options](../arrow_read_options.md)`::validate_offsets` may hold offsets that decrease or leave the child,
and a null row of a list view any offset and size (they are not checked): such a row has none, `{0, 0}`.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the row |

## Return value

The first item and one past the last.

## Complexity

Constant.

## Exceptions

- `std::logic_error` when the column is an empty handle (default-constructed).
- `std::invalid_argument` for a column that is no list or map.
- `std::out_of_range` for `i` past [size](size.md).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

struct reading {
    string station;
    double celsius = 0;
    optional<int> wind;
    vector<int> hours;

    void describe(field_list& f) {
        f.add("station", station);
        f.add("celsius", celsius);
        f.add("wind", wind);
        f.add("hours", hours);
    }
};

int main() {
    vector<reading> readings = {{"Oslo", -3.5, 4, {6, 12}}, {"Rome", 14.25, nullopt, {}},
                                {"Lima", 19, 11, {9}}};
    auto batch = office::record_batch::of(readings).value();

    auto hours = batch.column("hours").value();
    auto items = hours.child(0).int32s();
    auto [first, last] = hours.range(0);
    println("{} {}: {} {}", first, last, items[first], items[first + 1]);
}
```

Output:

```text
0 2: 6 12
```

## See also

- [child](child.md)
- [sgcl::office::arrow_column](README.md)
