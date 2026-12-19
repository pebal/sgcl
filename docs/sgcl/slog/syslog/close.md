[sgcl](../../README.md) › [slog](../README.md) › [syslog](README.md)

# sgcl::slog::syslog::close

```cpp
void close() const noexcept;
```

Ends the handler: no more messages. A handler of the [local](local.md) daemon closes its socket at the call, or, when
a send is in flight on another thread, that send closes it as it ends; the descriptor is closed exactly once, and no
datagram of the handler goes to a descriptor the system has handed out again. A handler over a remote connection
([(constructor)](syslog.md)) lets go of its writer: the connection is the program's, and stays open. A record after
the close is not sent and is counted in [dropped](dropped.md), as a failed send is. Every copy of the handle is the
same handler, closed too, and so is a handle moved from (a move copies the word); a second `close()` does nothing.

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
    io::buffer collector;  // a connection to a collector, here a buffer
    slog::syslog h(collector, {.app_name = "api", .hostname = "web-1"});
    slog::logger log(h);
    log.warn("sent");
    slog::syslog copy = h;
    copy.close();
    log.warn("after the close");
    h.close();  // closed already: nothing
    println("{} {}", h.dropped(), collector.text().find("after") == string::npos);
}
```

Output:

```text
1 true
```

## See also

- [dropped](dropped.md)
- [sgcl::slog::syslog](README.md)
