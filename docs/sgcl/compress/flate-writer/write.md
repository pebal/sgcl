[sgcl](../../README.md) › [compress](../README.md) › [flate](../flate/README.md) › [writer](README.md)

# sgcl::compress::flate::writer::write, async_write

```cpp
expected<size_t, io::error> write(span<const byte> data) const;                        // (1)
async::task<expected<size_t, io::error>> async_write(slice<const byte> data) const;    // (2)
```

Compresses `data` into `out`, in pieces of 64 KB, writing to `out` what each piece makes. The encoder keeps the
last bytes it has not decided on yet, so what is written comes out behind the input; [flush](flush.md) or
[close](close.md) sends the rest.

1. Blocks the calling thread for the writes of `out`.
2. Returns a task that does the same and gives the worker back between the pieces (a yield) and while `out`
   writes. The bytes are read when the task runs: `data` lives until the task is done.

The text forms (a string, a literal, a `std::string_view`) and one byte come from
[mixin::writer](../../io/mixin/writer/README.md).

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes to compress: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

The number of bytes taken, `data.size()`, or the writer's error: a failure of `out` (kept as the first error), a
write after the close (`io::errc::closed`), or the first error the writer gave before.

## Complexity

Linear in the size of `data`.

## Exceptions

- (1–2) `std::logic_error` when the writer is an empty handle (default-constructed), at the call: (2) before its task
  is made.
- (1) What the `write` of `out` throws; the errors of the stream and of the format are returned.
- (2) Nothing else: the task carries what it throws.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer sink;
    compress::flate::writer w(sink);
    auto n = w.write("hello, hello, hello");
    println("{} bytes taken, {} written", *n, sink.size());
    if (auto done = w.close(); !done) println("{}", done.error().message());
    println("{} written after the close", sink.size());
}
```

Output:

```text
19 bytes taken, 0 written
10 written after the close
```

In a task:

```cpp
#include <sgcl/async.h>
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> pack(io::buffer sink) {
    compress::flate::writer w(sink);
    for (int i : {1, 2, 3}) {
        co_await w.async_write(string("the same words again and again "));
    }
    if (auto done = co_await w.async_close(); !done) println("{}", done.error().message());
}

int main() {
    io::buffer sink;
    async::spawn(pack(sink)).wait();
    compress::flate::reader r(sink);
    println("{}", r.read_all_text()->size());
}
```

Output:

```text
93
```

## See also

- [flush](flush.md), [close](close.md): what comes out after the writes
- [sgcl::compress::flate::writer](README.md)
