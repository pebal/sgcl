[sgcl](../../README.md) › [office](../README.md) › [arrow_column](README.md)

# sgcl::office::arrow_column::text, bytes

```cpp
string_view text(uint64_t i) const;          // (1)
span<const byte> bytes(uint64_t i) const;    // (2)
```

The value of row `i`, where it lies in the batch, a view that holds nothing: it is valid while the column, a copy of
it or its batch lives.

1. A text of a `utf8`, `large_utf8` or `utf8_view` column.
2. The bytes of a `binary`, `large_binary`, `binary_view` or `fixed_size_binary` column (of `byte_width` 0 every
   value empty); of a `decimal128` or `decimal256` its 16 or 32 bytes; of a text column its text's bytes.

A batch read without [arrow_read_options](../arrow_read_options.md)`::validate_offsets` may hold offsets that
decrease or leave the data: such a value is empty, never read past its buffers. A loop over every value takes
[texts, binaries](texts.md), whose `[]` is inline.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the row |

## Return value

The value, a view of the batch's data.

## Complexity

Constant: a call into the library, the type checked.

## Exceptions

- `std::logic_error` when the column is an empty handle (default-constructed).
- `std::invalid_argument` for a column of another type, or a dictionary-encoded one (its values are its
  [dictionary](dictionary.md)'s).
- `std::out_of_range` for `i` past [size](size.md).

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

    auto station = batch.column("station").value();
    println("{} {}", station.text(1), station.bytes(1).size());
}
```

Output:

```text
Rome 4
```

## See also

- [texts, binaries](texts.md)
- [sgcl::office::arrow_column](README.md)
