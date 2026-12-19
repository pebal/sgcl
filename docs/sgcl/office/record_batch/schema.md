[sgcl](../../README.md) › [office](../README.md) › [record_batch](README.md)

# sgcl::office::record_batch::schema

```cpp
const vector<arrow_field>& schema() const;
```

The batch's [fields](../arrow_field.md), a column each, in order: the schema of the file or stream it was read from,
or of the type it was made of.

## Parameters

None.

## Return value

The fields.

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

    for (const auto& f : batch.schema()) {
        println(f.name);
    }
}
```

Output:

```text
station
celsius
wind
hours
```

## See also

- [arrow_field](../arrow_field.md)
- [sgcl::office::record_batch](README.md)
