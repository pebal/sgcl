[sgcl](../../README.md) › [slog](../README.md) › [journald](README.md)

# sgcl::slog::journald::close

```cpp
void close() const noexcept;
```

Ends the handler: no more entries. The socket is closed at the call, or, when a send is in flight on another thread,
by that send as it ends; the descriptor is closed exactly once, and no datagram of the handler goes to a descriptor
the system has handed out again. A record after the close is not sent and is counted in [dropped](dropped.md), as a
failed send is. Every copy of the handle is the same handler, closed too, and so is a handle moved from (a move
copies the word); a second `close()` does nothing.

Not calling it leaves the socket to the collector, which closes it when no handle and no logger holds the handler.

## Parameters

None.

## Return value

None.

## Complexity

Constant: at most one system call, the close of the socket.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    auto journal = slog::journald::open("myapp");
    if (!journal) {
        println("no journal here");
        return 0;
    }
    slog::logger log(slog::options{.handler = *journal});
    log.info("started");
    journal->close();
    log.info("after the close");
    println("{}", journal->dropped());
}
```

Sample output:

```text
no journal here
```

## See also

- [dropped](dropped.md)
- [sgcl::slog::journald](README.md)
