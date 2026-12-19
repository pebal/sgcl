[sgcl](../README.md) › [office](README.md)

# sgcl::office::arrow_type

```cpp
#include <sgcl/office/arrow.h>   // or <sgcl/office.h>

namespace sgcl::office {
    enum class arrow_type : uint8_t {
        null, boolean, int8, int16, int32, int64, uint8, uint16, uint32, uint64, float16, float32,
        float64,
        decimal128, decimal256, utf8, large_utf8, binary, large_binary, fixed_size_binary,
        utf8_view, binary_view,
        date32, date64, time32, time64, timestamp, duration, interval, list, large_list,
        fixed_size_list, list_view,
        struct_, map, dense_union, sparse_union, run_end_encoded, large_list_view
    };
}
```

The type of an Arrow column as the columnar format names it (Schema.fbs), an [arrow_field](arrow_field.md)'s
`type`; its parameters (a decimal's precision and scale, a time's unit, a timestamp's zone, a list's size) are the
field's other members. Every type is read; the values of the [arrow_column](arrow_column/README.md) accessors are
the type's own (a date32 an `int32` of days, a timestamp an `int64` of its unit).

| Value | Description |
|---|---|
| `null` | every value null; no buffer |
| `boolean` | a bit a value ([boolean](arrow_column/boolean.md)) |
| `int8`, `int16`, `int32`, `int64` | signed integers ([int8s, ..., int64s](arrow_column/int64s.md)) |
| `uint8`, `uint16`, `uint32`, `uint64` | unsigned integers |
| `float16`, `float32`, `float64` | IEEE 754 numbers; a half's bits by `uint16s` |
| `decimal128`, `decimal256` | a decimal of the field's precision and scale, 16 or 32 bytes little-endian ([bytes](arrow_column/text.md), [to_json](arrow_column/to_json.md) its text) |
| `utf8`, `large_utf8` | texts by 32-bit or 64-bit offsets ([text](arrow_column/text.md), [texts](arrow_column/texts.md)) |
| `binary`, `large_binary` | bytes by 32-bit or 64-bit offsets ([bytes](arrow_column/text.md), [binaries](arrow_column/texts.md)) |
| `fixed_size_binary` | `byte_width` bytes a value; of width 0 every value is empty |
| `utf8_view`, `binary_view` | texts and bytes as views: inline up to 12 bytes, else a buffer, an offset and a prefix |
| `date32`, `date64` | days (`int32`), milliseconds (`int64`) since 1970-01-01 |
| `time32`, `time64` | the time of day in the field's `unit`: s or ms (`int32`), us or ns (`int64`) |
| `timestamp` | an `int64` of the field's `unit` since the epoch, in its `timezone` (none: a wall clock) |
| `duration` | an `int64` of the field's `unit` |
| `interval` | year_month, day_time or month_day_nano by the field's `unit` |
| `list`, `large_list` | a list of the child's items by 32-bit or 64-bit offsets ([range](arrow_column/range.md)) |
| `fixed_size_list` | `list_size` items a value; of size 0 every value is an empty list |
| `list_view`, `large_list_view` | a list by an offset and a size a value |
| `struct_` | a value of the children, one a field |
| `map` | a list of entries, structs of a key and a value |
| `dense_union`, `sparse_union` | a value of one of the children, chosen by a type id |
| `run_end_encoded` | runs: the run ends and the values, two children |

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
        println("{} {}", f.name, f.type == office::arrow_type::utf8 ? "utf8" : "not utf8");
    }
}
```

Output:

```text
station utf8
celsius not utf8
wind not utf8
hours not utf8
```

## See also

- [arrow_field](arrow_field.md)
- [sgcl::office](README.md)
