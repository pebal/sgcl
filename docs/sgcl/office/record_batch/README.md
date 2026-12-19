[sgcl](../../README.md) › [office](../README.md)

# sgcl::office::record_batch

```cpp
#include <sgcl/office/arrow.h>   // or <sgcl/office.h>

namespace sgcl::office {
    class record_batch;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::record_batch` is rows of columns of one schema, Arrow's unit of data: read from a file or a stream by
an [arrow_reader](../arrow_reader/README.md), made of a program's values ([of](of.md)), written by an
[arrow_writer](../arrow_writer/README.md). Its [columns](column.md) view its buffers; its rows come back as values of
a program's type ([rows_as](rows_as.md)).

## Rules

- A handle of one word: a copy shares the batch. It holds what its buffers lie in (the mapped file, the bytes
  given, its own decompressed buffers) and its dictionaries.
- **The empty handle.** A default-constructed batch holds none: every operation throws `std::logic_error`
  ("sgcl::office::record_batch: an operation on an empty handle (default-constructed)") at the call,
  [rows_as](rows_as.md) too, before it gives a row. A moved-from batch is the same batch, a move of the word being a
  copy; a batch is given to an empty one by an assignment.
- A batch never changes: it is read from any number of threads at once.

## How it works

A batch read is checked once, when it is read: every buffer inside the message's body and as long as its column's
length needs, every offset's first and last inside its data. The rest of a column's values is checked when the
column is first taken ([column](column.md)), so a column never taken costs nothing more. A compressed body's
buffers are decompressed into the batch's own memory when it is read; otherwise the batch views the bytes. The
batch's columns, a node each with the lists of its children and buffers, are managed memory, so a batch let go of is
counted by the collector's trigger.

## Member functions

| Function | Description |
|---|---|
| [of](of.md) | a batch of a program's values (static) |

#### Observers

| Function | Description |
|---|---|
| [schema](schema.md) | its fields |
| [rows](rows.md) | its rows |
| [column_count](column_count.md) | its columns |
| [column](column.md) | a column, by index or name |
| [rows_as](rows_as.md) | its rows as values of a type |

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

    println("{} rows, {} columns", batch.rows(), batch.column_count());
    for (auto& r : batch.rows_as<reading>()) {
        println("{} {}", r->station, r->celsius);
    }
}
```

Output:

```text
3 rows, 4 columns
Oslo -3.5
Rome 14.25
Lima 19
```

## See also

- [arrow_reader](../arrow_reader/README.md), [arrow_writer](../arrow_writer/README.md)
- [arrow_column](../arrow_column/README.md)
- [sgcl::office](../README.md)
