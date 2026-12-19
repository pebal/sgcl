[sgcl](../../README.md) › [io](../README.md) › [file](README.md)

# sgcl::io::file::is_nonblocking

```cpp
bool is_nonblocking() const;
```

Checks whether the async operations of the file wait on the [reactor](../../async/readable.md) for readiness (a
non-blocking descriptor) rather than run on the [blocking pool](../../async/spawn_blocking.md). Chosen when the file is
made: [open](../open.md) makes a device non-blocking, and a FIFO on a system other than macOS, and leaves a regular
file, a directory, a terminal and a FIFO on macOS blocking; [pipe](../pipe.md) makes both ends non-blocking;
[from_fd](../from_fd.md) takes the descriptor's flags as they are, but on macOS a non-blocking FIFO or pipe it is given
is served by the pool, its flag kept, and is `false`. A file given to a child process as one of its streams
([command](../command/README.md)) is put in blocking mode then, as Go's `File.Fd()` puts it (the mode belongs to the
open file, which the child shares), and is `false` from that moment, whether the child is started or
[start](../command/start.md) fails later.

## Parameters

None.

## Return value

`true` for a file served by the reactor, `false` for one served by the pool.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::file f = io::create("plain.txt");
    auto [in, out] = io::pipe().value();
    println("{} {} {}", f.is_nonblocking(), in.is_nonblocking(), out.is_nonblocking());
}
```

Output:

```text
false true true
```

## See also

- [read, async_read](read.md): what each kind of file waits on
- [sgcl::io::file](README.md)
