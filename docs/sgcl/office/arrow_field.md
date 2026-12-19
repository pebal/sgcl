[sgcl](../README.md) › [office](README.md)

# sgcl::office::arrow_field

```cpp
#include <sgcl/office/arrow.h>   // or <sgcl/office.h>

namespace sgcl::office {
    struct arrow_field {
        string name;
        arrow_type type = arrow_type::int64;
        bool nullable = true;
        int32_t precision = 0;
        int32_t scale = 0;
        int32_t byte_width = 0;
        int32_t list_size = 0;
        string unit;
        string timezone;
        bool dictionary = false;
        arrow_type index_type = arrow_type::int32;
        bool keys_sorted = false;
        vector<int32_t> type_ids;
        vector<arrow_field> children;
        sorted_map<string, string> metadata;

        friend bool operator==(const arrow_field& a, const arrow_field& b) noexcept;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::arrow_field` is a column of an Arrow schema: its name, its [type](arrow_type.md) with the type's
parameters, whether it may hold nulls, whether it is dictionary-encoded, its children (a list's item, a struct's
fields, a union's branches) and its metadata. A schema is a `vector<arrow_field>`: a
[record_batch](record_batch/README.md)'s, an [arrow_reader](arrow_reader/README.md)'s, an
[arrow_writer](arrow_writer/README.md)'s. Two fields are equal when every member is.

## Member objects

| Object | Description |
|---|---|
| `name` | the column's name |
| `type` | its [arrow_type](arrow_type.md); `int64` |
| `nullable` | whether it may hold nulls; `true` |
| `precision` | a decimal's digits |
| `scale` | a decimal's digits after the point (negative: zeros before it) |
| `byte_width` | a `fixed_size_binary`'s bytes a value |
| `list_size` | a `fixed_size_list`'s items a value |
| `unit` | a time's, a timestamp's, a duration's unit (`"s"`, `"ms"`, `"us"`, `"ns"`); a date64's `"ms"`; an interval's kind (`"year_month"`, `"day_time"`, `"month_day_nano"`) |
| `timezone` | a timestamp's zone (`"UTC"`, `"Europe/Warsaw"`); empty: a wall clock |
| `dictionary` | dictionary-encoded: the column holds indices of `index_type` into a dictionary of `type`; `false` |
| `index_type` | a dictionary's indices' type; `int32` |
| `keys_sorted` | a map's keys sorted in each value; `false` |
| `type_ids` | a union's branches' ids, the i-th the id of the i-th child; empty: 0, 1, ... A row's id (an int8) names the branch of the last place holding it among the first ids, as many as the children; an id past the children, or outside int8, names none, and a row of no branch makes its column corrupt. pyarrow refuses a schema of more ids than children and an id outside 0..127; the reader takes both as said |
| `children` | a list's (`fixed_size_list`'s, `list_view`'s) item; a struct's fields; a map's one struct of key and value; a union's branches; a run-end column's run ends and values |
| `metadata` | the field's custom metadata, an extension type's name too (`ARROW:extension:name`) |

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

    const auto& hours = batch.schema()[3];
    println("{} nullable {}, item {}", hours.name, hours.nullable, hours.children[0].name);
    println(batch.schema()[2] == batch.schema()[2]);
}
```

Output:

```text
hours nullable false, item item
true
```

## See also

- [arrow_type](arrow_type.md)
- [record_batch::schema](record_batch/schema.md)
- [sgcl::office](README.md)
