[sgcl](../../README.md) › [office](../README.md) › [arrow_writer](README.md)

# sgcl::office::arrow_writer::write

```cpp
expected<void, error> write(const record_batch& b) const;
```

A batch, after its dictionaries when they changed since the batch before: its header and its buffers, 64-byte
aligned, each compressed when the writer was made so.

## Parameters

| Parameter | Description |
|---|---|
| `b` | the batch, of the writer's schema |

## Return value

Nothing, or the [error](../error/README.md): `invalid_argument` for a batch of another schema or a write after
[close](close.md); `unsupported` for a dictionary replaced in the file format; `io` for a failed write (kept).

## Complexity

Linear in the batch's bytes.

## Exceptions

- `std::logic_error` when the writer is an empty handle (default-constructed).
- `std::logic_error` when `b` is an empty batch (default-constructed), the batch's; nothing is written, and the
  writer goes on.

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

struct count {
    int n = 0;

    void describe(field_list& f) {
        f.add("n", n);
    }
};

int main() {
    vector<reading> readings = {{"Oslo", -3.5, 4, {6, 12}}, {"Rome", 14.25, nullopt, {}},
                                {"Lima", 19, 11, {9}}};
    auto batch = office::record_batch::of(readings).value();

    io::buffer out;
    auto w = office::arrow_writer::create(out, batch.schema()).value();
    println(w.write(batch).has_value());
    auto counts = office::record_batch::of(vector<count>{{7}}).value();
    println(w.write(counts).error().message());
}
```

Output:

```text
true
a batch of another schema than the writer's
```

## See also

- [close](close.md)
- [sgcl::office::arrow_writer](README.md)
