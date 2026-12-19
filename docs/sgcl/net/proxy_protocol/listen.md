[sgcl](../../README.md) › [net](../README.md) › [proxy_protocol](README.md)

# sgcl::net::proxy_protocol::listen, async_listen

```cpp
#include <sgcl/net/proxy_protocol.h>

namespace sgcl::net::proxy_protocol {
    expected<net::listener, io::error> listen(string_view address, const options& o = {});           // (1)
    async::task<expected<net::listener, io::error>> async_listen(string address,                     // (2)
                                                                 options o = {}) noexcept;
    expected<net::listener, io::error> listen(const net::listener& inner, const options& o = {});    // (3)
}
```

A listener whose `accept` gives connections whose PROXY header has been read: a plain
[net::listener](../listener/README.md), so that [net::http::server](../http/server/README.md), a
[socks5::server](../socks5-server/README.md) or [tls::listen](../tls/listen.md) takes it unchanged. A connection's
`remote_endpoint()` and `local_endpoint()` are the header's source and destination; its whole
[header](header/README.md) is [header_of](header_of.md)'s.

1. Binds `address` as [tcp::listen](../tcp/listen.md) does, on the calling thread.
2. The same for a task.
3. Over a listener the program made: a TCP one, or a unix one (the balancer on the same machine). Nothing waits;
   closing the listener returned closes `inner`.

The listener runs an accept loop of its own: each connection's header is read in a task of its own within
`o.header_timeout`, so that a client that is slow, or never speaks, holds no other up. A connection from a source
`o.trusted` does not name is handed out at once, its bytes untouched. A header that is broken, late, or missing when
`o.required` closes the connection, which never reaches `accept`. The header is read without a byte past it: the
first bytes the connection then reads are the client's. The connections ready wait for `accept` in a queue of 16; at
most `o.max_pending` connections are taken from the listener inside and not yet handed out, and past it the loop
takes no more until one leaves; a connection whose header has not come holds its place up to `o.header_timeout`.
These places have no share by address: before its header a connection's address is the proxy's (the balancer
that sends every client's), so a share would hold the proxy itself, and `o.header_timeout` bounds how long one
connection holds its place. An
error of the listener inside other than its close (one the reactor gives at once) is followed by a pause, 5 ms
doubling to a second, never a tight loop. A header whose first bytes came alone (`"P"`) is looked at again after a
pause of 1 ms doubling to 50 ms while nothing more comes. `close()` stops the accept loop, ends the accepts in
progress with `io::errc::closed` and closes the connections that were ready and not taken.

`o.required` false with no `o.trusted` is refused: every client could then name its own address, and an ordinary
client would still work, so nothing would show it. Over a unix socket, where `o.trusted` has no say (the file's
permissions decide who connects), it is taken.

## Parameters

| Parameter | Description |
|---|---|
| `address` | `"host:port"` or `":port"`, as [tcp::listen](../tcp/listen.md) takes it; port 0 is a free one |
| `inner` | the listener whose connections carry the header |
| `o` | the trusted sources, whether a header is required, its timeout, the connections pending at most |

## Return value

The listener, or `std::errc::invalid_argument` for `o.required` false with an empty `o.trusted`, nothing bound and
`inner` left open; (3) over a unix socket takes those options and returns the listener. (1–2) Or the
[io::error](../../io/error/README.md) of [tcp::listen](../tcp/listen.md) for an address it cannot bind
(`EADDRINUSE`).

## Complexity

The bind of [tcp::listen](../tcp/listen.md); each connection then costs a task and a look at its first bytes.

## Exceptions

- (1), (3) `std::system_error` when the accept loop starts the scheduler and a worker's thread cannot be started.
- (3) `std::logic_error` when `inner` is empty (default-constructed), at the call, before the options are checked.
- (2) None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/proxy_protocol.h>

using namespace sgcl;

int main() {
    net::proxy_protocol::options o;
    o.trusted = net::ip_set("127.0.0.0/8");
    net::listener incoming = net::proxy_protocol::listen("127.0.0.1:0", o);

    net::connection c = net::tcp::connect(incoming.local_endpoint());
    c.write("PROXY TCP4 203.0.113.7 192.0.2.1 51000 443\r\nhello\n");
    net::connection s = incoming.accept();
    println("{} -> {}", s.remote_endpoint(), s.local_endpoint());
    println("{}", **s.read_line());
    if (auto done = incoming.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
203.0.113.7:51000 -> 192.0.2.1:443
hello
```

A header missing where one is required closes the connection; the next one comes:

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/proxy_protocol.h>

using namespace sgcl;

int main() {
    net::listener incoming = net::proxy_protocol::listen("127.0.0.1:0");
    net::connection plain = net::tcp::connect(incoming.local_endpoint());
    plain.write("GET / HTTP/1.1\r\n\r\n");
    net::connection good = net::tcp::connect(incoming.local_endpoint());
    good.write("PROXY TCP6 2001:db8::7 2001:db8::1 4000 443\r\n");
    println("{}", net::connection(incoming.accept()).remote_endpoint());
    byte b[1];
    auto r = plain.read(b);  // the end, or a reset: the listener closed it
    println("closed: {}", !r || *r == 0);
    if (auto done = incoming.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
[2001:db8::7]:4000
closed: true
```

## See also

- [options](options.md)
- [header_of](header_of.md)
- [connect, async_connect](connect.md): the other side
- [tls::listen](../tls/listen.md): TLS over it
- [proxy_protocol](README.md)
