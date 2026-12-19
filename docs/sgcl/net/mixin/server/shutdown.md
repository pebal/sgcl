[sgcl](../../../README.md) › [net](../../README.md) › [mixin](../README.md) › [server](README.md)

# sgcl::net::mixin::server\<D\>::shutdown

```cpp
void shutdown() const;
```

Ends the server gracefully on the calling thread: `D`'s `async_shutdown()` waited for. The listeners are
closed, the connections in progress let finish as the protocol says (an HTTP response, an IMAP command, a gRPC
call, an MQTT DISCONNECT sent), and the call returns when they have; every `serve` of the server then returns
[errc](../../errc.md)`::server_closed`. It is Go's `Server.Shutdown`. For a thread of the program's, never a worker.
Takes part where `D` has `async_shutdown`: `ntp::server` and `snmp::agent` have none, and `close()` ends them.

There is no limit on the wait: a connection that never finishes holds it. A limit is
`co_await async::with_timeout(s.async_shutdown(), 10s)` ([with_timeout](../../../async/with_timeout.md)) in a task,
then `close()`.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the number of connections, and the time the active ones take to finish.

## Exceptions

`std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::grpc::server srv;
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    srv.shutdown();
    println("{}", serving.wait().error().code() == net::errc::server_closed);
}
```

Output:

```text
true
```

## See also

- [serve](serve.md), [serve_tls](serve_tls.md): what it ends
- [sgcl::net::mixin::server](README.md)
