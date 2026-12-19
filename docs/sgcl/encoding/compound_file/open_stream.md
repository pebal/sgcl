[sgcl](../../README.md) › [encoding](../README.md) › [compound_file](README.md)

# sgcl::encoding::compound_file::open_stream

```cpp
expected<io::reader, error> open_stream(string_view path) const;                              // (1)
expected<io::reader, error> open_stream(std::same_as<std::nullptr_t> auto) const = delete;    // (2)
```

A reader of the stream of a path: each read gives the next bytes of the stream into the caller's buffer, and the
reader ends with the stream's size. Nothing is read when it is made. The reader holds the compound file; readers of
any streams may be open at once. No bound of [limits](../compound_file_limits.md) applies: what is read is what the
caller's buffer takes.

2. Deleted: `nullptr` does not compile, which would otherwise reach the key's view: the keys are text, and a null
   pointer is none.

## How it works

A read follows the stream's chain from where the last one stopped: in the mini stream 64 bytes at a time, otherwise
as many sectors that follow each other in the file as the buffer takes, one read of the file (or one copy from
memory) a run. The reader keeps its place in the chain and allocates nothing as it reads. The chains, and the bytes
of each stream the file holds, were checked when the file was opened; a read that would still leave them, or reach
past the end of a file that shrank since, ends with an `io::error`, never with bytes made up.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the stream's path, compared without case |

## Return value

The reader, or the [error](../error/README.md) `errc::missing_field` when no stream has that path (none, or a
storage).

## Complexity

Constant; each read linear in the bytes it gives.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::compound_file_writer w;
    w.add_stream("Log", vector<byte>(10000));
    auto file = encoding::compound_file::read(w.to_bytes().value()).value();

    io::reader r = file.open_stream("Log").value();
    vector<byte> room(4096);
    size_t total = 0;
    for (;;) {
        size_t n = r.read(room).value();
        if (n == 0) {
            break;
        }
        println(n);
        total += n;
    }
    println(total);
}
```

Output:

```text
4096
4096
1808
10000
```

## See also

- [stream](stream.md): a stream's bytes whole
- [io::reader](../../io/reader/README.md)
- [sgcl::encoding::compound_file](README.md)
