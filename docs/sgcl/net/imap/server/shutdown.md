[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [server](README.md)

# sgcl::net::imap::server::shutdown, async_shutdown

```cpp
void shutdown() const;                            // (1), from net::mixin::server
async::task<> async_shutdown() const noexcept;    // (2)
```

Ends the server gracefully: the listeners closed, the sessions waiting for a command (or idling) told `BYE
[UNAVAILABLE]` and closed, the others ending after their command with the same BYE; returns when all have ended. A
limit on it is `co_await async::with_timeout(srv.async_shutdown(), 10s)`, then [close](close.md).

A connection accepted but not yet started when `shutdown` begins is closed without a greeting (no `* OK`).

1. Blocks the calling thread: the exchange runs on the scheduler and the thread waits for it. For a thread of the
   program, never a worker.
2. Returns a task that does the same, for a task to `co_await`.

(1) comes from [net::mixin::server](../../mixin/server/shutdown.md), the form for a thread: (2) waited for.

## Parameters

None.

## Return value

None.

## Complexity

That of the commands in progress.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/imap.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    mail.append("alice", "INBOX", "From: Bob <bob@example.com>\r\nSubject: Lunch\r\n\r\nNoon?\r\n");
    net::imap::server srv;
    srv.backend = mail;
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));

    net::imap::client::options o;
    o.user = "alice";
    o.password = "secret";
    o.security = net::imap::security::none;   // the loopback, no TLS
    string address = "127.0.0.1:" + to_string(l.local_endpoint().port());
    net::imap::client session = net::imap::client::connect(address, o);
    srv.shutdown();
    println("{} {}", srv.connections(), session.noop().has_value());
    srv.close();
}
```

Output:

```text
0 false
```

## See also

- [close](close.md)
- [sgcl::net::imap::server](README.md)
