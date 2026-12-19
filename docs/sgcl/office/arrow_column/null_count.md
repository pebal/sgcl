[sgcl](../../README.md) › [office](../README.md) › [arrow_column](README.md)

# sgcl::office::arrow_column::null_count

```cpp
uint64_t null_count() const;
```

The column's nulls, as the batch declares them.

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

    println("{} {}", batch.column("wind")->null_count(), batch.column("station")->null_count());
}
```

Output:

```text
1 0
```

## See also

- [is_null](is_null.md)
- [sgcl::office::arrow_column](README.md)
