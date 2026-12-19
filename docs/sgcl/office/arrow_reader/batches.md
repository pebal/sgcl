[sgcl](../../README.md) › [office](../README.md) › [arrow_reader](README.md)

# sgcl::office::arrow_reader::batches

```cpp
generator<expected<record_batch, error>> batches() const;
```

Every batch in order: a file's by index, a stream's as its messages come (its dictionary messages applied on the
way, its end marker or its end ending the generator). A failure is the generator's last element. A stream's batches
are read once: a second generator of the same stream goes on where the first stopped.

## Parameters

None.

## Return value

A generator of [batches](../record_batch/README.md); its last element the [error](../error/README.md) of a message.

## Complexity

Linear in the messages read.

## Exceptions

`std::logic_error` when the reader is an empty handle (default-constructed), at the call: no generator is made.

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

    uint64_t rows = 0;
    for (auto& b : office::arrow_reader::from_bytes(file.data())->batches()) {
        rows += b->rows();
    }
    println(rows);
}
```

Output:

```text
6
```

## See also

- [batch](batch.md)
- [stream](stream.md)
- [sgcl::office::arrow_reader](README.md)
