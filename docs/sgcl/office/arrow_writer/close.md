[sgcl](../../README.md) › [office](../README.md) › [arrow_writer](README.md)

# sgcl::office::arrow_writer::close

```cpp
expected<void, error> close() const;
```

The end of the stream (its end marker), and for the file format the footer: the schema and the blocks of the
dictionaries and the batches, its length and the closing magic. A file made by `create(path)` is closed. Called
again, it gives the same result.

## Parameters

None.

## Return value

Nothing, or the [error](../error/README.md): one kept from a write before, `io` for a failed write or close.

## Complexity

Linear in the batches written (the footer's blocks).

## Exceptions

`std::logic_error` when the writer is an empty handle (default-constructed).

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
    auto w = office::arrow_writer::create(out, batch.schema()).value();
    w.write(batch);
    println(w.close().has_value());
    println(w.write(batch).error().message());
}
```

Output:

```text
true
a write after close
```

## See also

- [create](create.md)
- [sgcl::office::arrow_writer](README.md)
