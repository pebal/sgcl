[sgcl](../../README.md) › [office](../README.md) › [avro_file_writer](README.md)

# sgcl::office::avro_file_writer::close

```cpp
expected<void, error> close() const;
```

The last block written (when it holds records), and a file made by `create(path)` closed. Called again, it gives
the same result.

## Parameters

None.

## Return value

Nothing, or the [error](../error/README.md) `io` of the last write or of the file's close.

## Complexity

The last block's compression.

## Exceptions

`std::logic_error` when the writer is an empty handle (default-constructed).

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
    w.write(user{"Ann", 1, nullopt});
    auto before = out.size();
    println(w.close().has_value());
    println(out.size() > before);
}
```

Output:

```text
true
true
```

## See also

- [create](create.md)
- [sgcl::office::avro_file_writer](README.md)
