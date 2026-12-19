[sgcl](../../README.md) › [office](../README.md) › [avro_file_writer](README.md)

# sgcl::office::avro_file_writer::write

```cpp
template<class T>
expected<void, error> write(const T& value, const mapper_view<T>& v = mapper_view<T>()) const;
```

A value of `T` as the next record, encoded by the writer's schema as
[avro::encode](../../encoding/avro/encode.md) encodes it, into the block being gathered; a full block is compressed
and written.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value |
| `v` | the entries and their names; `T`'s own by default |

## Return value

Nothing, or the [error](../error/README.md): `invalid_argument` for a write after [close](close.md), `io` for a
failed write of a block.

## Complexity

Linear in the value; a block's compression when it fills.

## Exceptions

- `std::logic_error` when the writer is an empty handle (default-constructed).
- `std::invalid_argument`, naming the field, when the value's view does not fit the schema or nests past what
  [avro::encode](../../encoding/avro/encode.md) walks.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

struct user {
    string name;
    int64_t id = 0;
    optional<string> email;

    void describe(field_list& f) {
        f.add("name", name);
        f.add("id", id);
        f.add("email", email);
    }
};

int main() {
    auto schema = encoding::avro_schema::of<user>();

    io::buffer out;
    auto w = office::avro_file_writer::create(out, schema).value();
    println(w.write(user{"Ann", 1, nullopt}).has_value());
    if (auto done = w.close(); !done) println("{}", done.error().message());
    println(w.write(user{"Bob", 2, nullopt}).error().message());
}
```

Output:

```text
true
a write after close
```

## See also

- [write_json](write_json.md)
- [sgcl::office::avro_file_writer](README.md)
