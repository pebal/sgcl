[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [name_server](README.md)

# sgcl::net::dns::name_server::shutdown, async_shutdown

```cpp
void shutdown() const;                            // (1), from net::mixin::server
async::task<> async_shutdown() const noexcept;    // (2)
```

Gracefully: the sockets and listeners closed, the HTTP servers of [serve_https](serve_https.md) closed, the stream
connections waiting for a query closed, the others after the answers in flight; the secondaries' timers stopped. A question waiting on an upstream is not cancelled: over a
stream its answer is written when it comes, so a shutdown may last up to the upstream's timeout times its attempts (an
iterative resolution, up to 64 queries' timeouts); over UDP its answer has no socket left. [close](close.md) cancels
such questions at once. Returns when every connection has ended; every serve returns `net::errc::server_closed`.

1. Waits on the calling thread, as [task::wait](../../async/task/wait.md) is for a thread.
2. The same for a task.

(1) comes from [net::mixin::server](../mixin/server/shutdown.md), the form for a thread: (2) waited for.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the connections.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    auto serving = async::spawn(ns.async_serve(u));
    ns.shutdown();
    println("{}", serving.wait().error().message());
}
```

Sample output:

```text
dns serve 127.0.0.1:52344: server closed
```

## See also

- [close](close.md): at once
- [sgcl::net::dns::name_server](README.md)
