[sgcl](../../README.md) › [office](../README.md) › [arrow_column](README.md)

# sgcl::office::arrow_column::texts, binaries

```cpp
expected<arrow_texts, error> texts() const;          // (1)
expected<arrow_binaries, error> binaries() const;    // (2)
```

Every value of the column at once, a view read in place by an inline `[i]` or a range-for
([arrow_texts, arrow_binaries](../arrow_texts/README.md)):

1. Of a `utf8` or `large_utf8` column.
2. Of a `binary` or `large_binary` column.

The offsets were checked when the column was taken, so nothing more is done here; a batch read without
[arrow_read_options](../arrow_read_options.md)`::validate_offsets` has them checked whole here. A view type
(`utf8_view`, `binary_view`) is read by [text, bytes](text.md); a dictionary-encoded column's values are its
dictionary's, `dictionary().texts()`.

## Parameters

None.

## Return value

The view, or the [error](../error/README.md) `corrupt` for offsets that decrease (a batch read without
`validate_offsets`).

## Complexity

Constant; linear in the column for a batch read without `validate_offsets`.

## Exceptions

- `std::logic_error` when the column is an empty handle (default-constructed).
- `std::invalid_argument` for a column of another type, a view type or a dictionary-encoded one.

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
    for (auto s : stations) {
        println(s);
    }
}
```

Output:

```text
Oslo
Rome
Lima
```

## See also

- [arrow_texts, arrow_binaries](../arrow_texts/README.md)
- [text, bytes](text.md)
- [sgcl::office::arrow_column](README.md)
