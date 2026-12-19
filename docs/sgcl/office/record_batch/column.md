[sgcl](../../README.md) › [office](../README.md) › [record_batch](README.md)

# sgcl::office::record_batch::column

```cpp
expected<arrow_column, error> column(size_t i) const;            // (1)
expected<arrow_column, error> column(string_view name) const;    // (2)
```

1. The column of index `i`, from 0. A literal `0` is this index, not a name.
2. The first column of the name, taken as (1).

The column's values are checked the first time it is taken (the batch's read checked their buffers' sizes):
offsets never decreasing (unless the batch was read without
[arrow_read_options](../arrow_read_options.md)`::validate_offsets`), dictionary indices, union type ids, runs and
views inside their data. A corrupt column is an error every time it is taken; the batch's other columns read.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the column's index |
| `name` | the column's name |

## Return value

The [column](../arrow_column/README.md), or the [error](../error/README.md): `corrupt` for a column whose values leave
its data; (2) `invalid_argument` when the batch has no column of the name.

## Complexity

(1) constant once the column was taken, linear in the column the first time; (2) also linear in the batch's
columns (the name looked up).

## Exceptions

- `std::logic_error` when the batch is an empty handle (default-constructed).
- `std::out_of_range` for `i` past [column_count](column_count.md) (the caller's).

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

    println(batch.column(1)->float64s()[0]);
    println(batch.column("Celsius").error().message());
}
```

Output:

```text
-3.5
no column named "Celsius"
```

## See also

- [arrow_column](../arrow_column/README.md)
- [sgcl::office::record_batch](README.md)
