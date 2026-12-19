[sgcl](../../README.md) › [slog](../README.md) › [syslog](README.md)

# sgcl::slog::syslog::dropped

```cpp
uint64_t dropped() const noexcept;
```

Returns the messages whose write failed: a full local queue, a connection broken, a message too large for one
datagram — never split, and past `INT_MAX` bytes (0x7ffff000 on Linux), the most one system call is given, refused
before the call — and every message that came after [close](close.md), or after a remote write that failed or came
back short (the writer let go of then, as `close()` does). A handler returns nothing to the logger, so this is where a
lost message shows.

## Parameters

None.

## Return value

The count.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

struct Broken {
    using families = sgcl::families<io::family::writer>;

    expected<size_t, io::error> write(span<const byte>) {
        return unexpected(io::error(io::errc::closed, "write"));
    }
};

int main() {
    tracked_ptr b = make_tracked<Broken>();  // a program's stream: made with make_tracked
    slog::syslog h(io::writer(b), {.app_name = "a", .hostname = "h"});
    slog::logger log(h);
    log.info("lost");
    println("{}", h.dropped());
}
```

Output:

```text
1
```

## See also

- [handle](handle.md)
- [sgcl::slog::syslog](README.md)
