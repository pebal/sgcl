[sgcl](../../README.md) › [encoding](../README.md) › [email](README.md)

# sgcl::encoding::email::load, async_load

```cpp
static expected<email, error> load(string_view path);                                     // (1)
static expected<email, error> load(string_view path, const limits& l);                    // (2)
static async::task<expected<email, error>> async_load(string path, limits l) noexcept;    // (3)
```

A message read from the file at `path` (an .eml) as [parse](parse.md) reads one, the file read whole.

1. Within the default limits.
2. Within `l`.
3. (2) for a task, the file read on the blocking pool.

The form of (1) for a task, `email::async_load(path)`, is [mixin::file_format's](../mixin/file_format/load.md), (1)
run on the blocking pool.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file |
| `l` | the limits |

## Return value

The message, or the [error](../error/README.md) of [parse](parse.md), or `errc::io` with the file's `io_error()` for a file that cannot be read.

## Complexity

Linear in the size of the file.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;


int main() {
    io::write_file("hello.eml", "Subject: Hello\r\n\r\nHi.\r\n");
    println("{}", encoding::email::load("hello.eml")->subject());
    println("{}", encoding::email::load("none.eml").error().message());
}
```

Output:

```text
Hello
input/output error: open none.eml: No such file or directory
```

## See also

- [parse](parse.md)
- [save, async_save](save.md)
- [mixin::file_format::load](../mixin/file_format/load.md): the form of (1) for a task
- [email](README.md)
