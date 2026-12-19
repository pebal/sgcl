[sgcl](../../README.md) › [office](../README.md) › [arrow_column](README.md)

# sgcl::office::arrow_column::boolean

```cpp
bool boolean(uint64_t i) const;
```

The value of row `i` of a `boolean` column, its bit.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the row |

## Return value

The value.

## Complexity

Constant.

## Exceptions

- `std::logic_error` when the column is an empty handle (default-constructed).
- `std::invalid_argument` for a column of another type.
- `std::out_of_range` for `i` past [size](size.md).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

struct flag {
    bool on = false;

    void describe(field_list& f) {
        f.add("on", on);
    }
};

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

    auto ok = office::record_batch::of(vector<flag>{{true}, {false}})->column(0).value();
    println("{} {}", ok.boolean(0), ok.boolean(1));
}
```

Output:

```text
true false
```

## See also

- [is_null](is_null.md)
- [sgcl::office::arrow_column](README.md)
