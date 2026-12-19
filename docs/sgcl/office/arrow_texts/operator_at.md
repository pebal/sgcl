[sgcl](../../README.md) › [office](../README.md) › [arrow_texts](README.md)

# sgcl::office::arrow_texts::operator[], arrow_binaries::operator[]

```cpp
string_view operator[](uint64_t i) const noexcept;         // (1), arrow_texts
span<const byte> operator[](uint64_t i) const noexcept;    // (2), arrow_binaries
```

The value of row `i`, where it lies in the batch's data: (1) a text, (2) bytes. Inline, with no check: `i` is below
[size](size.md), as a vector's `[]` asks.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the row, below `size()` |

## Return value

The value, a view of the batch's data, valid while the view of the column or its batch lives.

## Complexity

Constant: two loads of the offsets.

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

    println("{} {}", stations[0], stations[2]);
}
```

Output:

```text
Oslo Lima
```

## See also

- [arrow_column::text](../arrow_column/text.md): the checked call
- [sgcl::office::arrow_texts, arrow_binaries](README.md)
