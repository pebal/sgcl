[sgcl](../../README.md) › [net](../README.md) › [socks5](../socks5/README.md) › [server](README.md)

# sgcl::net::socks5::server::shutdown, async_shutdown

```cpp
void shutdown() const;                            // (1), from net::mixin::server
async::task<> async_shutdown() const noexcept;    // (2)
```

Gracefully: the listeners closed, the clients in progress left to end by themselves; returns when they have. A
CONNECT whose dial ends, or a BIND whose peer comes, after `shutdown` began gets its reply and its relay. A relay
whose client is done (a half close, or its connection gone) waits on its target, which may answer still: with a target
that says nothing it ends at `idle_timeout`, 10 min by default, and `shutdown` waits as long. A [close](close.md)
meanwhile, from another thread or a task, ends every relay at once and lets the wait return.

`shutdown` waits on the calling thread; a task awaits `async_shutdown`.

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
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::socks5::server proxy;
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(proxy.async_serve(l));
    proxy.shutdown();
    println("{}", serving.wait().error().code() == net::errc::server_closed);
}
```

Output:

```text
true
```

## See also

- [close](close.md)
- [server](README.md)
