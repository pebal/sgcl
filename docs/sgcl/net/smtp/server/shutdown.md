[sgcl](../../../README.md) › [net](../../README.md) › [smtp](../README.md) › [server](README.md)

# sgcl::net::smtp::server::shutdown, async_shutdown

```cpp
void shutdown() const;                            // (1), from net::mixin::server
async::task<> async_shutdown() const noexcept;    // (2)
```

Gracefully: the listeners closed, the sessions waiting for a command closed, the others answered 421 after the
command they are in; returns when all of them have ended.

A connection accepted but not yet started when `shutdown` begins is closed without a greeting (no 220).

`shutdown` waits on the calling thread; a task awaits `async_shutdown`.

(1) comes from [net::mixin::server](../../mixin/server/shutdown.md), the form for a thread: (2) waited for.

## Parameters

None.

## Return value

None.

## Complexity

As long as the sessions take.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::smtp::server srv;
    srv.hostname = "mx.example";
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = string::concat("smtp://", l.local_endpoint().to_string());
    net::smtp::client c = net::smtp::client::connect(url);
    srv.shutdown();
    println("{}", c.noop().has_value());
    serving.wait();
}
```

Output:

```text
false
```

## See also

- [close](close.md)
- [server](README.md)
