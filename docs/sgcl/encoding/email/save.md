[sgcl](../../README.md) › [encoding](../README.md) › [email](README.md)

# sgcl::encoding::email::save, async_save

```cpp
expected<void, error> save(string_view path) const;                               // (1)
expected<void, error> save(string_view path, const write_options& o) const;       // (2)
async::task<expected<void, error>> async_save(string path,                        // (3)
                                              write_options o) const noexcept;
```

The message into the file at `path` (an .eml), made or written over.

1. As [to_string](to_string.md) writes it for 7 bits.
2. As `o` says.
3. (2) for a task, the file written on the blocking pool.

The form of (1) for a task, `m.async_save(path)`, is [mixin::file_format's](../mixin/file_format/save.md), the
message copied into the task and (1) run on the blocking pool. No line of a field is longer than 998 characters, as
[to_string](to_string.md) writes it.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file |
| `o` | how the message is written |

## Return value

Nothing, or the [error](../error/README.md) `errc::io` with the file's `io_error()`, without a place.

## Complexity

Linear in the size of the message.

## Exceptions

- (1–2) What [to_string](to_string.md) throws: `invalid_argument` for a field other than an unstructured one with a
  word that does not fit a line of 998 characters; the file is then not written.
- (3) None from the call; awaiting the task throws what (2) throws.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;


int main() {
    encoding::email m("a@example.com", {"b@example.com"}, "Saved", "body");
    println("{}", m.save("saved.eml").has_value());
    println("{}", encoding::email::load("saved.eml")->subject());
    println("{}", m.save("no/such/dir/x.eml").error().code() == encoding::errc::io);
}
```

Output:

```text
true
Saved
true
```

## See also

- [load, async_load](load.md)
- [mixin::file_format::save](../mixin/file_format/save.md): the form of (1) for a task
- [email](README.md)
