[sgcl](../../README.md) › [office](../README.md) › [record_batch](README.md)

# sgcl::office::record_batch::rows

```cpp
uint64_t rows() const;
```

The batch's rows: every column's [size](../arrow_column/size.md).

## Parameters

None.

## Return value

The count.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the batch is an empty handle (default-constructed).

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

    println(batch.rows());
}
```

Output:

```text
3
```

## See also

- [column_count](column_count.md)
- [sgcl::office::record_batch](README.md)
