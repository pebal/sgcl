[sgcl](../../README.md) › [office](../README.md)

# sgcl::office::arrow_column

```cpp
#include <sgcl/office/arrow.h>   // or <sgcl/office.h>

namespace sgcl::office {
    class arrow_column;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::arrow_column` is a column of a [record_batch](../record_batch/README.md): its
[field](field.md), its values viewed where its buffers lie — a mapped file's pages, a read buffer, or the
decompressed buffers the batch owns — and never copied. A column of fixed width gives its values as a `span` of
the type's own ([int64s](int64s.md) and the others); a text or binary column a value a call
([text, bytes](text.md)) or all at once ([texts, binaries](texts.md)); a nested column its
[children](child.md); and any value comes as a [json](../../encoding/json/README.md) ([to_json](to_json.md)).

## Rules

- A handle of one word holding its batch: the batch, and the file or the bytes under it, live as long as one of its
  columns does. A view a column gives (the `span` of [int64s](int64s.md), the `string_view` of [text](text.md))
  holds nothing: it is valid while the column, a copy of it or its batch lives.
- A column is got from [record_batch::column](../record_batch/column.md), which checks its values the first time
  it is taken; the accessors check only the type, once a call.
- What the data does wrong is an error returned; what the caller does wrong throws: an accessor of another type
  (`std::invalid_argument`), a row or a child past the end (`std::out_of_range`), an empty column
  (`std::logic_error`).
- **The empty handle.** A default-constructed column holds none: every operation throws `std::logic_error`
  ("sgcl::office::arrow_column: an operation on an empty handle (default-constructed)") at the call. A moved-from
  column is the same column, a move of the word being a copy; a column is given to an empty one by an assignment.
- A null's slot holds whatever the writer put there (0, as most do): [is_null](is_null.md) tells a null.

## How it works

A column is the batch's node of its field and the subtree under it. Its buffers are views: the validity bitmap,
the values or offsets, the data, as the format lays them out; when the file's body is compressed (LZ4 frame,
Zstandard), the batch decompressed each buffer once when it was read and holds it. The typed spans are those
buffers as they are; a value of a text column is two offsets and a view of the data. When the column is first
taken its values are checked against its layout (offsets never decreasing, dictionary indices inside the
dictionary, union ids, run ends, views inside their data: linear in the column, once), so no accessor reads past a
buffer.

## Member functions

#### Observers

| Function | Description |
|---|---|
| [field](field.md) | the column's [arrow_field](../arrow_field.md) |
| [size](size.md) | its rows |
| [null_count](null_count.md) | its nulls |
| [is_null](is_null.md) | whether a row is null |

#### Values

| Function | Description |
|---|---|
| [int8s, int16s, int32s, int64s, uint8s, uint16s, uint32s, uint64s, float32s, float64s](int64s.md) | the values of a column of fixed width |
| [boolean](boolean.md) | a boolean's value |
| [text, bytes](text.md) | a text's, a binary's value |
| [texts, binaries](texts.md) | every value of a text or binary column at once |
| [to_json](to_json.md) | any value as json, at most 64 parts and 64 bytes of text a byte its batch holds |

#### Nested columns

| Function | Description |
|---|---|
| [child_count](child_count.md) | the children |
| [child](child.md) | a child column |
| [range](range.md) | where a list's row lies in its child |
| [dictionary](dictionary.md) | a dictionary-encoded column's dictionary |

## Complexity

Every member constant, but [to_json](to_json.md), linear in the value it makes.

## Example

```cpp
#include <sgcl/core.h>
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

    auto celsius = batch.column("celsius")->float64s();
    auto wind = batch.column("wind").value();
    for (int i : range(int(batch.rows()))) {
        auto value = wind.to_json(i)->to_string();
        println("{} {} {}", celsius[i], wind.is_null(i) ? "-" : "wind", value);
    }
}
```

Output:

```text
-3.5 wind 4
14.25 - null
19 wind 11
```

## See also

- [record_batch](../record_batch/README.md)
- [arrow_texts, arrow_binaries](../arrow_texts/README.md)
- [sgcl::office](../README.md)
