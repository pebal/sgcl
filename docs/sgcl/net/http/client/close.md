[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [client](README.md)

# sgcl::net::http::client::close

```cpp
void close() const noexcept;
```

Ends the client's work, for this object and every copy of it, since the copies share one pool:

- every connection of the pool is closed, idle or in use, HTTP/1.1 and HTTP/2;
- a request in flight ends with `io::errc::closed`, and so does a response whose body is being read;
- the dials under way are stopped;
- the passwords of the protection spaces kept after a 401 are zeroed, and so is the pool's key for proxy passwords.

After it, every request through any copy (`send`, `get`, `head`, `post`, `download`, `websocket` and their async forms)
answers `io::errc::closed` before a connection is dialed or a cache is asked. A `download` leaves no file. Go's
`Client` has no `Close`; its `Transport.CloseIdleConnections` is [close_idle_connections](close_idle_connections.md),
which leaves the connections in use to their requests.

The settings are each copy's own public fields, and `close()` leaves them as they are, `credentials` among them. A
program that set a password zeroes its own copy by resetting the field, `web.credentials.reset()`. A copy that sends
through the pool copies the credentials for that one exchange, and that copy is zeroed when the exchange ends.

## How it works

The pool keeps the connections that carry an exchange or a body not read yet, held weakly: a response the program
drops lets its connection go as before. Where nothing else keeps the connection's state, the response, the
connection and its transport go in the same collection, and the collector closes the socket, as before. Where
something else keeps that state alive, the next prune of the list after the collection closes the transport, and so
does `close()`. A prune runs when the list reaches twice what the last one kept, or 64 entries. The pool does this
because the collector reads a coroutine's frame conservatively: a word there that only looks like a pointer can keep
the connection's state alive, and with it the socket, for as long as that word stays. `close()` marks the pool closed under its lock and
takes everything out of it:

- the idle connections;
- the HTTP/2 connections;
- the dials that requests wait for;
- the connections in use;
- the protection spaces.

The protection spaces are zeroed there. A step that adds to the pool (a connection held or put back, an HTTP/2
connection, a protection space after a 401) takes the same lock and looks at the mark first, so
whatever an exchange in flight brings after `close()` is closed rather than kept. The pool's lock is released before
the rest happens:

- **The dials** run under a stop token of the pool, and the token is stopped. A request waiting for its dial answers at
  once. A `dial` function of the program gets that token, stopped too. A function that heeds it ends its dial early. A
  function that does not heed it runs to its end, its request waiting for it, and the connection it makes is closed as
  it comes.
- **The HTTP/1.1 connections** are closed, and so is the transport of a dropped response the collector has taken
  but whose connection is still alive. A read or a write blocked on one ends with `io::errc::closed`.
- **Each HTTP/2 connection** sends its GOAWAY if the socket takes it at once. Every open stream is reset with
  `io::errc::closed`, and the connection ends with its reader and its writer. Its timer of pings ends at once. The
  timer entry it was sleeping on fires at its time (10 ms to 1 s) and finds nobody.

Nothing waits: `close()` may be called from a task, a worker or a callback of the library. A task it wakes is queued,
and none of its steps throws. A second call, through any copy, finds the mark and does nothing.

Each exchange checks the mark at its start and when it takes or keeps a connection. A request on a kept connection
pays no lock beyond those it took before. A new connection pays two locks to be held: one when its transport is
connected, and one when its dial ends, which binds the record to the connection made over the transport (the TLS
connection, or the transport itself on plain HTTP). One that goes back to the pool is let go of under the lock the
return takes anyway. One that is not kept pays a third lock to be let go of, and so does a new HTTP/2 connection
when the pool's HTTP/2 list takes it.

A child stop source of the pool's token is made for a program's `dial` function, the dial to a proxy through it
included, and for the name lookup of a `socks5://` proxy. The default dial and a proxy's connection without a
program's `dial` use the pool's token directly.

A credential the program keeps elsewhere is not reached: the client's settings fields and a request's own
`set_credentials` or `set_authorization` stay where the program put them.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the connections of the pool, idle and in use, and in its protection spaces (256 at most).

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("GET /hello", [](net::http::request, net::http::response_writer w) {
        w.write("hello\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::http::client web;
    auto copy = web;
    print("{}", web.get(base + "/hello")->text().value());
    web.close();   // the pool closed, its kept connection with it, for every copy
    auto refused = copy.get(base + "/hello");
    println("{}", refused.error().code() == io::errc::closed);
    copy.close();  // closed already: nothing more
    srv.close();
}
```

Output:

```text
hello
true
```

## See also

- [close_idle_connections](close_idle_connections.md): the idle connections alone, the client still open
- [credentials](../credentials.md): what a 401 is answered with, and whose copy is zeroed when
- [sgcl::net::http::client](README.md)
