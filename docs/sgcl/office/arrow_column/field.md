[sgcl](../../README.md) › [office](../README.md) › [arrow_column](README.md)

# sgcl::office::arrow_column::field

```cpp
const arrow_field& field() const;
```

The column's [arrow_field](../arrow_field.md): its name, type, parameters and children, as the schema has it.

## Parameters

None.

## Return value

The field.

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

    auto hours = batch.column(3).value();
    println("{} {}", hours.field().name, hours.field().type == office::arrow_type::list);
}
```

Output:

```text
hours true
```

## See also

- [record_batch::schema](../record_batch/schema.md)
- [sgcl::office::arrow_column](README.md)
