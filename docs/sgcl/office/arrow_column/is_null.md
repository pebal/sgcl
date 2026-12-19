[sgcl](../../README.md) › [office](../README.md) › [arrow_column](README.md)

# sgcl::office::arrow_column::is_null

```cpp
bool is_null(uint64_t i) const;
```

Whether row `i` is null: its bit of the validity bitmap clear, or a column of the `null` type. A union's row is never
null itself (its branch's value may be); a row past the end is.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the row |

## Return value

`true` for a null.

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

    auto wind = batch.column("wind").value();
    println("{} {} {}", wind.is_null(0), wind.is_null(1), wind.is_null(3));
}
```

Output:

```text
false true true
```

## See also

- [null_count](null_count.md)
- [sgcl::office::arrow_column](README.md)
