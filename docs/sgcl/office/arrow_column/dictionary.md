[sgcl](../../README.md) › [office](../README.md) › [arrow_column](README.md)

# sgcl::office::arrow_column::dictionary

```cpp
arrow_column dictionary() const;
```

A dictionary-encoded column's dictionary: a column of the field's type whose values the column's indices (its
integer accessor of `index_type`) point at. In a stream a dictionary may grow by deltas or be replaced between
batches; a batch's column views the dictionary as it was when the batch was read. A delta read without
[arrow_read_options](../arrow_read_options.md)`::validate_offsets` is appended with only its first and last offsets
checked: a value whose offsets decrease or leave the data is empty from [text, bytes](text.md), and the
dictionary's [texts, binaries](texts.md) refuse it (`corrupt`). The record batches a program makes
([of](../record_batch/of.md)) are not dictionary-encoded: their columns are read from files written elsewhere
(pyarrow's `dictionary_encode`, pandas' categoricals).

## Parameters

None.

## Return value

The dictionary's column.

## Complexity

Constant.

## Exceptions

- `std::logic_error` when the column is an empty handle (default-constructed).
- `std::invalid_argument` for a column that is not dictionary-encoded.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>
#include <stdexcept>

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

    auto station = batch.column("station").value();
    println(station.field().dictionary);
    try {
        station.dictionary();
    } catch (const std::invalid_argument& e) {
        println(e.what());
    }
}
```

Output:

```text
false
sgcl::office::arrow_column::dictionary: a column of another type (station)
```

## See also

- [arrow_field](../arrow_field.md)
- [sgcl::office::arrow_column](README.md)
