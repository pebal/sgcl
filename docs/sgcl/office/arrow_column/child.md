[sgcl](../../README.md) › [office](../README.md) › [arrow_column](README.md)

# sgcl::office::arrow_column::child

```cpp
arrow_column child(size_t i) const;
```

The column's child `i`: a list's items, all of them (a row's are its [range](range.md)), a struct's field, a map's
entries (a struct of key and value), a union's branch, a run-end column's run ends (0) and values (1). It holds the
batch, as its parent does.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the child, below [child_count](child_count.md) |

## Return value

The child column.

## Complexity

Constant.

## Exceptions

- `std::logic_error` when the column is an empty handle (default-constructed).
- `std::out_of_range` for `i` past the children.

## Example

```cpp
#include <sgcl/core.h>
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
    for (uint64_t k : range(batch.rows())) {
        auto [first, last] = hours.range(k);
        print("{}:", readings[k].station);
        for (uint64_t j : range(first, last)) {
            print(" {}", items[j]);
        }
        println();
    }
}
```

Output:

```text
Oslo: 6 12
Rome:
Lima: 9
```

## See also

- [range](range.md)
- [child_count](child_count.md)
- [sgcl::office::arrow_column](README.md)
