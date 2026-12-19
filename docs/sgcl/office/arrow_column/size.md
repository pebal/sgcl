[sgcl](../../README.md) › [office](../README.md) › [arrow_column](README.md)

# sgcl::office::arrow_column::size

```cpp
uint64_t size() const;
```

The column's rows: the batch's [rows](../record_batch/rows.md) for a column of the batch, a list's items all
together for its child.

## Parameters

None.

## Return value

The count.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the column is an empty handle (default-constructed).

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

    println("{} {}", batch.column(3)->size(), batch.column(3)->child(0).size());
}
```

Output:

```text
3 3
```

## See also

- [record_batch::rows](../record_batch/rows.md)
- [sgcl::office::arrow_column](README.md)
