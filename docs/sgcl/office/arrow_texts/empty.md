[sgcl](../../README.md) › [office](../README.md) › [arrow_texts](README.md)

# sgcl::office::arrow_texts::empty, arrow_binaries::empty

```cpp
bool empty() const noexcept;
```

Whether the column has no rows.

## Parameters

None.

## Return value

`true` when `size()` is 0.

## Complexity

Constant.

## Exceptions

None.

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

    auto stations = batch.column("station")->texts().value();

    println(stations.empty());
}
```

Output:

```text
false
```

## See also

- [size](size.md)
- [sgcl::office::arrow_texts, arrow_binaries](README.md)
