[sgcl](../../README.md) › [office](../README.md) › [arrow_texts](README.md)

# sgcl::office::arrow_texts::size, arrow_binaries::size

```cpp
uint64_t size() const noexcept;
```

The column's rows, its nulls included.

## Parameters

None.

## Return value

The count.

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

    println(stations.size());
}
```

Output:

```text
3
```

## See also

- [empty](empty.md)
- [sgcl::office::arrow_texts, arrow_binaries](README.md)
