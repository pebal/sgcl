[sgcl](../../README.md) › [office](../README.md)

# sgcl::office::arrow_texts, arrow_binaries

```cpp
#include <sgcl/office/arrow.h>   // or <sgcl/office.h>

namespace sgcl::office {
    class arrow_texts;
    class arrow_binaries;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::arrow_texts` is every value of a `utf8` or `large_utf8` column at once, as
[arrow_column::texts](../arrow_column/texts.md) gives it: the column's offsets and data where they lie, checked
whole when taken, so that [operator\[\]](operator_at.md) is a read in place, inline, with no call and no check;
and a range of the same values for `for` and `std::ranges`. `sgcl::office::arrow_binaries` is the same of a `binary`
or `large_binary` column ([binaries](../arrow_column/texts.md)), its values `span<const byte>`.

Where [arrow_column::text](../arrow_column/text.md) is a call into the library a value, checked each time, these
are what a loop over a column's every string should take.

## Rules

- A value holding the column's batch, as the column does: its values live as long as it, or the batch. A value
  given by `[]` or the iterator (a `string_view`, a `span`) holds nothing: it is valid while the view or the batch
  lives, and a value kept longer is copied (`string(s)`).
- Its iterators are valid while the view lives, as a container's: name the view before a loop,
  `auto names = *col.texts(); for (auto s : names)`, never a loop over `*col.texts()` itself.
- A null's value is what its offsets give, as the format writes it: an empty value (check
  [is_null](../arrow_column/is_null.md)).

## How it works

The offsets (32-bit, or 64-bit for the large types) and the data stay where the batch holds them: in the mapped
file, in the bytes given, or in the batch's own buffer when the body was compressed. Their order was checked once
when the column was taken (or by `texts()` itself for a batch read without `validate_offsets`), so a value is two
loads of its offsets and a view of the data: about 0.7 ns a value, against some 4 ns a value by
[text](../arrow_column/text.md). Nothing is copied or allocated a value.

## Member types

| Type | Definition |
|---|---|
| `iterator` | a random-access iterator whose `*` is the value, a `string_view` (`span<const byte>` for `arrow_binaries`); an input iterator to C++17's algorithms |

## Member functions

#### Element access

| Function | Description |
|---|---|
| [operator\[\]](operator_at.md) | the value of a row |

#### Iterators

| Function | Description |
|---|---|
| [begin](begin.md) | the first value |
| [end](end.md) | past the last |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | whether the column has no rows |
| [size](size.md) | its rows |

## Complexity

Every member constant.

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
        println("{} ({} bytes)", s, s.size());
    }
}
```

Output:

```text
Oslo (4 bytes)
Rome (4 bytes)
Lima (4 bytes)
```

## See also

- [arrow_column::texts, binaries](../arrow_column/texts.md)
- [arrow_column](../arrow_column/README.md)
- [sgcl::office](../README.md)
