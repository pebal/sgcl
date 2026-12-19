[sgcl](../../README.md) › [office](../README.md) › [arrow_reader](README.md)

# sgcl::office::arrow_reader::batch_count

```cpp
size_t batch_count() const;
```

How many batches the file holds, by its footer; 0 for a stream, whose batches are known as they come.

## Parameters

None.

## Return value

The count.

## Complexity

Constant.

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

    println(office::arrow_reader::from_bytes(file.data())->batch_count());
}
```

Output:

```text
2
```

## See also

- [batch](batch.md)
- [sgcl::office::arrow_reader](README.md)
