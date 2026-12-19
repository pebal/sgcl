[sgcl](../../README.md) › [office](../README.md) › [arrow_reader](README.md)

# sgcl::office::arrow_reader::batch

```cpp
expected<record_batch, error> batch(size_t i) const;
```

The file's batch of index `i`, from 0, read from its block: its buffers viewed in the file (or decompressed), sized
and checked. Each call reads the batch again; batches are read in any order, from any number of threads.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the batch's index |

## Return value

The [batch](../record_batch/README.md), or the [error](../error/README.md): `invalid_argument` for a stream or an index
past [batch_count](batch_count.md); `corrupt` for a message the format does not allow; `limit_exceeded` past the
options.

## Complexity

Linear in the batch's nodes, and in its bytes when they are decompressed.

## Exceptions

`std::logic_error` when the reader is an empty handle (default-constructed).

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

    io::buffer file;
    auto w = office::arrow_writer::create(file, batch.schema()).value();
    w.write(batch);
    w.write(batch);
    if (auto done = w.close(); !done) println("{}", done.error().message());

    auto reader = office::arrow_reader::from_bytes(file.data()).value();
    println(reader.batch(1)->column("station")->text(1));
    println(reader.batch(2).error().message());
}
```

Output:

```text
Rome
no batch 2 (a file of 2)
```

## See also

- [batches](batches.md)
- [sgcl::office::arrow_reader](README.md)
