[sgcl](../../README.md) › [office](../README.md) › [arrow_column](README.md)

# sgcl::office::arrow_column::int8s, int16s, int32s, int64s, uint8s, uint16s, uint32s, uint64s, float32s, float64s

```cpp
span<const int8_t> int8s() const;
span<const int16_t> int16s() const;
span<const int32_t> int32s() const;
span<const int64_t> int64s() const;
span<const uint8_t> uint8s() const;
span<const uint16_t> uint16s() const;
span<const uint32_t> uint32s() const;
span<const uint64_t> uint64s() const;
span<const float> float32s() const;
span<const double> float64s() const;
```

The values of a column of fixed width, of the type's own width: `int32s` of `int32`, `date32` and `time32`;
`int64s` of `int64`, `date64`, `time64`, `timestamp` and `duration`; `uint16s` of `uint16` and of `float16`'s bits;
each other of its type. A dictionary-encoded column's integer accessor of its `index_type` gives its indices. The
span views the column's buffer, a value a row; a null's slot holds what the writer put there. It holds nothing: it is
valid while the column, a copy of it or its batch lives.

## Parameters

None.

## Return value

The values, a view of the column's buffer.

## Complexity

Constant.

## Exceptions

- `std::logic_error` when the column is an empty handle (default-constructed).
- `std::invalid_argument` for a column of another type.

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

    auto celsius = batch.column("celsius")->float64s();
    auto wind = batch.column("wind")->int32s();
    println("{} {} {}", celsius.size(), celsius[1], wind[2]);
}
```

Output:

```text
3 14.25 11
```

## See also

- [is_null](is_null.md)
- [arrow_type](../arrow_type.md)
- [sgcl::office::arrow_column](README.md)
