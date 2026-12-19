[sgcl](../../README.md) › [office](../README.md) › [arrow_reader](README.md)

# sgcl::office::arrow_reader::stream

```cpp
static expected<arrow_reader, error> stream(const io::reader& in, const arrow_read_options& o = {});
```

A reader of the stream format from an [io::reader](../../io/reader/README.md) (a socket, a pipe, a file read
through): its schema message read now, its batches by [batches](batches.md) as they come. Each message is read into
memory of its own, its declared length trusted only as far as the bytes that arrive. A stream with only `async_read`
is asked at most 32 KiB a read, since each read of it takes a managed block of the request's size
([bounce](../../io/reader/read.md#how-it-works)), so the blocks grow with the stream, not with a message's length
times its pieces.

## Parameters

| Parameter | Description |
|---|---|
| `in` | the stream |
| `o` | the bounds of the reading ([arrow_read_options](../arrow_read_options.md)) |

## Return value

The reader, or the [error](../error/README.md): `not_recognized` for a stream that is empty or no Arrow stream, `io`
for a failed read, `corrupt` and `limit_exceeded` for its schema message.

## Complexity

Linear in the schema message.

## Exceptions

`std::invalid_argument` when `in` is an empty reader (default-constructed, or made of an empty stream or a null
pointer), at the call; nothing is made.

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

    io::buffer pipe;
    auto w = office::arrow_writer::create(pipe, batch.schema(), {.file = false}).value();
    w.write(batch);
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto reader = office::arrow_reader::stream(pipe).value();
    for (auto& b : reader.batches()) {
        println(b->rows());
    }
}
```

Output:

```text
3
```

## See also

- [batches](batches.md)
- [sgcl::office::arrow_reader](README.md)
