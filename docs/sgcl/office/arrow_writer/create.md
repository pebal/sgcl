[sgcl](../../README.md) › [office](../README.md) › [arrow_writer](README.md)

# sgcl::office::arrow_writer::create

```cpp
static expected<arrow_writer, error> create(const string& path, const vector<arrow_field>& schema,    // (1)
                                            const arrow_write_options& o = {});
static expected<arrow_writer, error> create(const io::writer& out,                                    // (2)
                                            const vector<arrow_field>& schema,
                                            const arrow_write_options& o = {});
```

A writer of the schema, its schema message written now:

1. Into a new file, made or emptied; the file is closed by [close](close.md).
2. Into a stream (a file, an [io::buffer](../../io/buffer/README.md), a socket), the caller's, written to and never
   closed.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file |
| `out` | the stream |
| `schema` | the fields, every batch's |
| `o` | the format, the compression, the metadata ([arrow_write_options](../arrow_write_options.md)) |

## Return value

The writer, or the [error](../error/README.md) `io` for a file that cannot be made or a write that fails.

## Complexity

Linear in the schema.

## Exceptions

- (1) None.
- (2) `std::invalid_argument` when `out` is an empty writer (default-constructed, or made of an empty stream or a
  null pointer), at the call; nothing is made.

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

    io::buffer out;
    auto w = office::arrow_writer::create(out, batch.schema(), {.file = false});
    println("{} {}", w.has_value(), out.size() > 0);
}
```

Output:

```text
true true
```

## See also

- [arrow_write_options](../arrow_write_options.md)
- [sgcl::office::arrow_writer](README.md)
