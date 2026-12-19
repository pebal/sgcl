[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md)

# sgcl::net::http::server

```cpp
#include <sgcl/net/http/server.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class server
    : public net::mixin::server<server> {
    public:
        using families = sgcl::families<net::family::server>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`net::http::server` is Go's `http.Server` and `ServeMux` in one: routes are registered with a handler each
([route](route.md), the patterns of Go 1.22), [serve](serve.md) listens and runs one task for each
connection, and [shutdown](shutdown.md) or [close](close.md) ends it. A handler is a function of
`(request, response_writer)` that returns `void`, for one that never waits (a [write](../response_writer/write.md) only
buffers), or `async::task<>`, for one that reads the body or calls another service; the server tells the two apart
by the type. The same handlers serve HTTP/1.1 and HTTP/2, on a plain port and over TLS 1.3
([serve_tls](serve_tls.md), or a listener of [tls::listen](../../tls/listen.md)); over TLS a handler reads the
client's certificate, when the config asks for one, and whether its session was resumed through the request's
[tls](../request/tls.md).

A server is a word and its settings: a `tracked_ptr` to the routes and the connections, which the copies share, as
the copies of a [connection](../../connection/README.md) share it, and the [settings](#member-objects) — the limits, the
timeouts, the HTTP/2 switches, `on_error`, the access log — as fields of the handle itself, so that each copy has its
own. They are read when `serve` is called, for the connections that `serve` accepts. Against Go, the head has a
timeout and a smaller limit by default (10 s and 32 KB, where Go has none and 1 MB), a body has a limit (32 MB, Go's
`http.MaxBytesReader` made the default) and, over HTTP/1.1, a wait for its next bytes (60 s, where Go has none), a
write waits at most 60 s for the socket to take more of it (Go: no bound), a `serve` takes at most 10 000
connections at once (Go: no limit), and no Content-Type is guessed.

## Rules

- The routes, the middlewares ([use](use.md)), [not_found](not_found.md) and [access_log](access_log.md) are set before `serve`, the
  settings too. [route](route.md), [use](use.md) and [not_found](not_found.md) called after a serve of the server or
  of a copy began (the call of a `serve` form, one that then failed included) throw `std::logic_error`, since the
  serve already reads a table they would change; an access log or a setting changed after `serve` was called does
  not reach its connections.
- `serve`, `serve_tls` and `shutdown` block the calling thread (main's: `server.serve(":8080")` is Go's
  `ListenAndServe`), the connections served on the scheduler meanwhile; a task writes `co_await
  server.async_serve(...)` and `co_await server.async_shutdown()`. A handler runs on a worker: one that waits uses
  the `async_` forms.
- A handler or a [middleware](../middleware.md) that throws gets a 500 when nothing of its response was sent yet.
  Once the head has gone (it flushed, or streamed a part of its body), the response is broken off, never ended as
  whole: over HTTP/1.1 nothing more is sent (a chunked body gets no last chunk, a body of the handler's
  Content-Length stays short of it, what was written after the last flush is dropped) and the connection is closed,
  so a client's read of the body fails (the module's [client](../client/README.md): `io::errc::unexpected_eof`;
  curl exits 18); over HTTP/2 the stream is reset INTERNAL_ERROR (the client: `std::errc::connection_reset`; curl
  exits 92). Two bodies broken off read as whole, and the server cannot change it: to an HTTP/1.0 client a flushed
  body ends with the connection, where the close is the end (over TLS too, since the server's close sends
  close_notify), and to an HTTP/1.1 or HTTP/1.0 client a body every byte of whose Content-Length went before the
  throw is whole (over HTTP/2 the stream is still reset). Either way `on_error` hears of the throw (a line on stderr
  by default); over HTTP/1.1 the connection ends, over HTTP/2 the connection and its other streams go on; the
  server goes on. What `on_error` itself throws is dropped: a hook of the log never keeps a connection's places or
  ends the server.
- A log or a hook of the program's that runs once the response has gone — the [access log](access_log.md)'s logger, a
  [request_log](../request_log/README.md)'s, the end of a [session](../session/README.md)'s or an idempotency key's
  exchange — and throws ends neither that response nor the connection: `on_error` is told once, with the request's
  method and target and the exception's `what()` (a constant text for an exception that is no `std::exception`),
  every other such hook of the exchange still runs, and the connection serves its next request.
- Fields a handler cannot send (a name that is not a token, a value with CR, LF, NUL or another control: a user's
  text that would split the response) are answered the same way: nothing of that head is sent, a 500 of the
  server's own goes instead, `on_error` names the field, and a flush before it returns `std::errc::invalid_argument`
  ([response_writer](../response_writer/README.md)).
- Errors are values, `expected<void, io::error>` ([io::error](../../../io/error/README.md)): `serve` returns
  [errc](../../errc.md)`::server_closed` after `shutdown` or `close`, as Go's `ErrServerClosed`.

### The head

The head is read under `read_header_timeout` (10 s), counted from its first byte, and a connection kept alive waits
`idle_timeout` (120 s) for that byte. Past `max_header_bytes` (32 KB) it is 431. The head is held to RFC 9112 and
RFC 9110 and refused with its status, the connection closed:

- the request line: one SP between the parts, a method that is a token, a target of ASCII without controls in one
  of the four forms (asterisk for OPTIONS only, authority for CONNECT only), `HTTP/1.0` or `HTTP/1.1` exactly
  (another version is 505);
- the fields: a bare CR anywhere, whitespace between a name and its colon, whitespace before the first field,
  obs-fold, a name that is not a token, NUL or a control but HTAB in a value, all 400; a bare LF ends a line, as
  RFC 9112 §2.2 allows;
- the framing: Transfer-Encoding with Content-Length is 400; a coding other than exactly `chunked` 501, `chunked`
  twice 400, Transfer-Encoding in HTTP/1.0 400; a Content-Length that is not `1*DIGIT`, past 2^63 − 1, or lengths
  that disagree (fields or list items) 400;
- chunked: a size of hex digits only, bounded; extensions by their grammar, the line at most 4 KB; strictly CRLF
  after the size line and after the data; the size lines' bytes past what the data forgives (16 bytes and twice the
  data a chunk; past 16 KB more, Go's rule against CVE-2023-39326: one byte a chunk passes, 4 KB of extensions around
  each byte do not) 400; a framing field in the trailers (Content-Length, Transfer-Encoding, Host, Trailer) 400;
- Host: none in HTTP/1.1, or two, or one that is not an authority, 400; a target in absolute-form
  (`GET http://example.com/ HTTP/1.1`) has its authority taken for the request's host, the Host field ignored
  (RFC 9112 §3.2.2), so that the routes and [url](../request/url.md) see the same host; one of another scheme than
  `http` or `https`, or without a host, is 400;
- `Expect: 100-continue` sends `100 Continue` when the handler first reads the body, and not at all when it does not
  or when the response's head has gone before the read (a 1xx after the final response would be taken for the answer
  to the next request); a request whose `100 Continue` was never sent has its connection end with the response, its
  body never waited for (Go's rule). Any other expectation is 417. In an HTTP/1.0 request `Expect` is ignored: such a
  client cannot read a 100 and sends its body at once.

### The body and the response

- The body is read by the handler ([request](../request/README.md)), each read bounded by `max_body_bytes` (32 MB; 0 for
  none): a Content-Length past it is 413 before the handler runs, and a body that grows past it while read fails the
  read with `body_too_large`; a handler that wrote nothing then gets a 413 from the server.
- A read of the body waits at most `body_idle_timeout` (60 s) for the next bytes, each read anew, never past
  `read_timeout` when that is set: a client sending the body slower than that (slow POST) has the read fail with
  `std::errc::timed_out`; over HTTP/1.1 a handler that wrote nothing gets a 408 from the server, over HTTP/2 the
  stream is reset. A hijack takes the connection with the server's deadline, not a body's.
- A Content-Length is the client's number: a body read whole goes into memory of at most what has come plus 64 KB,
  doubling as its bytes come and never past the length, so that heads declaring a megabyte and sending nothing hold no
  megabyte each.
- What the handler leaves unread is read after the response, up to 256 KB (Go's bound); past that, or a length that
  says more, the response says `Connection: close` and the connection ends, the writing half first and the rest read
  and dropped for half a second, so that the client reads the response before the close. Over TLS the writing half's
  `close_notify` is awaited first, in the connection's task, at most until the response's `write_timeout` runs out
  when one is set, else 5 s ([close_write](../../connection/close_write.md)).
- The response is the [response_writer](../response_writer/README.md)'s: sent whole after the handler with its
  Content-Length, or flushed and chunked; `Connection: close` when the request asked for it, for HTTP/1.0 without
  keep-alive, during a shutdown, or after an error. Pipelined requests are served in turn.
- A write of the connection that waits for the client to take its next bytes waits at most `write_idle_timeout`
  (60 s; zero for none): past it the write fails with `std::errc::timed_out` and the connection ends. The bound starts
  again each time the socket can take more of the write, so it bounds a stall, never a response: a client that takes
  a step of the response within each bound (a large download, an event stream to a reader of normal speed) is never
  cut by it. It holds for every write of a connection over HTTP/1.1, plain and over TLS alike: the head, a body sent
  whole, the writer's writes and flushes, a file of [write](../response_writer/write.md) (`sendfile` included),
  chunked and streamed bodies, [Server-Sent Events](../event_stream/README.md), a
  [reverse proxy](../reverse_proxy/README.md)'s relay, and a connection taken over
  ([hijack](../response_writer/hijack.md), a [WebSocket](../websocket/README.md)'s accept), which keeps its place
  meanwhile. Over HTTP/2 it bounds the connection's writes (below). A handler waiting in a flush sees the flush fail.
  The cut gives back what the client held: the connection's place of `max_connections` and of its address's share,
  its task, its buffers, an open file of its body; a client holding stalled responses holds its places for the bound
  at most. `write_timeout` keeps its meaning, the whole response from the end of its head (zero by default: none,
  since a large download or an event stream cannot have one); with both set, a write waits until the earlier of the
  two, and a write deadline set while a wait arms the bound is kept. Go has no such bound: its `WriteTimeout` is the
  whole response's.
- What the bound does not catch, by design: the server sees a client's reads only as the client's window opens, in
  steps its system chooses, and the socket can take more only then (measured on macOS over the loopback: anything up
  to 51 KB of reads with an 8 KB send buffer, about 260 KB with the default buffers). A client that reads steadily
  but takes less than one such step within the bound is cut while it reads (at the 60 s default, a client reading
  less than roughly a step a minute). The decision stops holding where readers slower than one send buffer per bound
  must be served; lifting it takes the system's count of bytes not yet sent, read at the bound's end, which moved
  here only at the same moments and moved a stalled client's cut from one bound to two.
- `on_error` is told of a cut once per connection. A response over HTTP/1.1 is told with its request,
  `a response to GET /path cut by write_idle_timeout: ` and the write's error; a target of the absolute form (a URL)
  is shown without its user information (`GET http://user:pw@h/x?q` as `GET http://h/x?q`), a path or `*` as it came.
  A cut no response tells of (an HTTP/2 connection's frames, a refusal the server wrote itself) is told at the
  connection's end with the client's address, `a connection of 127.0.0.1:port cut by write_idle_timeout: ` and the
  error of the timeout, one line for an HTTP/2 connection whatever streams it carried. Nothing is told of a slow
  reader that is not cut, of a write that ended at `write_timeout`'s deadline, or of a connection taken over: its
  writes are the program's, which sees their error itself. The [access log](access_log.md) writes its line for a cut
  response as for any other.
- Over the pair of [connection::in_memory](../../connection/in_memory.md), a
  [simulated_network](../../simulated_network/README.md) and an SSH channel (a listener of
  [ssh::client::listen](../../ssh/client/listen.md), `ssh -R`) the bound holds as over a socket, and there the
  client's progress is exact, so each byte taken starts it again: the reader's take of the bytes a write offers (the
  pair in memory), room the reader's read gave on the link once the write takes it (the simulated network, on its
  clock: under [sgcl::sim](../../../sim/README.md) the run's, the same for every run of a seed), a window adjust of at
  least a byte (the SSH channel). An adjust of zero bytes, the SSH connection's keep-alives and a simulated link that
  delivers nothing (a cut, a latency past the bound) start nothing. Over the SSH channel the bound covers the write's
  wait for the window; a packet already handed to the SSH connection waits on that connection's socket, whose writes
  no server's bound covers.

### Connections

- A `serve` takes at most `max_connections` (10 000) connections at once; one accepted past them is closed at once,
  nothing read or made for it, and a connection's end gives its place to the next. A hijacked connection (a
  WebSocket) keeps its place until it is closed, or let go of and collected, seen within a second. Zero is no
  limit, Go's (its `netutil.LimitListener` waits instead).
- One peer address holds at most `max_connections_per_address` of a `serve`'s connections at once; one accepted past
  them is closed at once, nothing read or made for it, as one past `max_connections`. Zero, the default, holds no
  address to a share: a server behind a load balancer or a reverse proxy sees every connection from the proxy's
  address, and a share on by default would close the proxy's connections past it; a server that faces its clients,
  or reads them through [proxy_protocol::listen](../../proxy_protocol/listen.md), sets one. The address is the connection's remote address without its port, an IPv4-mapped IPv6 address
  taken as its IPv4 address (a client counts once whether it reaches a dual-stack listener or an IPv4 one); a
  connection without an IP address (a Unix socket's) counts in no address. Each connection is checked once, as it is
  accepted: against `max_connections` first, its place taken, then against its address's share, which gives that
  place back when it refuses, so a connection either check refuses takes no place of the other. The places are
  counted per `serve`, as those of `max_connections` are, and a connection's place is given back when it ends,
  whatever ends it (the client, a timeout, [shutdown](shutdown.md), [close](close.md), a handler or a hook of the
  program's that throws, whose exception the server catches and tells `on_error`, nothing of it reaching
  [on_unhandled](../../../async/on_unhandled.md)); a hijacked connection keeps
  its address's place until it is closed, as it keeps its place of `max_connections`, with or without a
  `max_connections`.
- The share is zero by default because a server behind a load balancer or a reverse proxy sees every connection come
  from the proxy's address: a share there would close the connections past it with nothing told to anyone.
  [real_ip](../real_ip/README.md) changes a request's [remote_endpoint](../request/remote_endpoint.md), never the
  connection's, so it does not move the share; through a listener of
  [proxy_protocol::listen](../../proxy_protocol/listen.md) the address is the header's source, the client the
  balancer saw. A server that sees its clients' own addresses, directly or through such a listener, sets the share.
- What the share does not catch: an IPv6 client holds a /64 or more, so many addresses, each with a share of its own,
  and it can still take every place (lifting that takes a share per prefix, a /64 or a /24, beside the one per
  address); clients behind one NAT or proxy share one address's places, so a server for many of them raises the share
  or sets `0`. On [serve_tls](serve_tls.md) the TLS handshake comes first: a connection past either limit is closed
  after its handshake, and the handshakes in progress count in neither: the [TLS config](../../tls/config.md)'s
  `max_handshakes` and `max_handshakes_per_address` bound them ([tls::listen](../../tls/listen.md)).

### HTTP/2

- **When.** Over TLS a connection is HTTP/2 when its handshake agreed on `"h2"` by ALPN (`http2`, on by default;
  [serve_tls](serve_tls.md) puts `"h2"` in the list, a listener of one's own names it itself). On a plain
  port it is HTTP/2 when `h2c` is on and the connection begins with the client's preface (HTTP/2 by prior
  knowledge, RFC 9113 §3.3; the Upgrade of HTTP/1.1 is not offered, RFC 9113 dropped it); anything else on that port
  is HTTP/1.1, as before. Because h2c shares the port with HTTP/1.1, bytes that are not the preface are an HTTP/1.1
  request (answered 400), not a GOAWAY: the one case of h2spec's where the plain port differs (over TLS it passes). A
  preface cut short is waited for as a head is, `read_header_timeout` from its first byte.
- **The same handler.** A request comes to the same route and handler as over HTTP/1.1, with
  [request::proto](../request/proto.md) `"HTTP/2.0"` (`"HTTP/1.1"` or `"HTTP/1.0"` otherwise; the client's
  [response::proto](../response/proto.md) likewise). The response is the same [response_writer](../response_writer/README.md):
  written whole, it goes as HEADERS (with its Content-Length) and DATA with END_STREAM; `async_flush` sends HEADERS
  and DATA without END_STREAM, and the rest follows. A response broken off after its head (a handler's throw, a
  [reverse proxy](../reverse_proxy/README.md)'s backend that failed half-way, a [webdav](../../webdav/README.md) file
  short of its length) is reset INTERNAL_ERROR, never ended by END_STREAM; so is a flushed body that is not the
  Content-Length the handler set before its first flush (short of it or past it), which END_STREAM would make a
  malformed response (RFC 9113 §8.1.1). A file of the body that cannot be read after the head resets the stream
  CANCEL. The fields of a connection (Connection, Keep-Alive,
  Proxy-Connection, Transfer-Encoding, Upgrade) are not sent, names go in lower case.
  [hijack](../response_writer/hijack.md) gives `std::errc::operation_not_supported`: a stream is not a connection (Go
  has no Hijacker in HTTP/2). The request's trailers are [request::trailers](../request/trailers.md) after its body;
  CONNECT is 405 in this version, and nothing is pushed.
- **Streams.** A connection carries up to `max_concurrent_streams` requests at once, each its handler in a task of
  its own; one past them is refused (REFUSED_STREAM, the client retries it). A request whose declared body is at most
  16 KB, and which does not ask `Expect: 100-continue`, has its handler started when the first bytes of its body come
  rather than with its HEADERS (Go starts it with the HEADERS); the handler sees the same request. Flow control is per
  stream and per connection: the server announces windows of 1 MB and gives them back as the handler reads the body,
  and sends within the client's.
- **Limits.** `max_header_bytes` is the SETTINGS_MAX_HEADER_LIST_SIZE announced: a request's fields past it are
  answered 431 on its stream and the connection lives; a field block whose bytes pass max(2 × that, 64 KB) ends the
  connection before it is decoded (CVE-2023-45288). A malformed request (RFC 9113 §8.1.1, §8.2, §8.3.1: a name that is
  not a token in lower case, a value with NUL, CR, LF or another control but HTAB or with a space or a tab at either
  end, a pseudo-field unknown, repeated or after a regular one, a field of a connection, TE other than trailers,
  :method missing or not a token, :scheme or :path missing for a method other than CONNECT, a :scheme that is not a
  scheme, a :path that is not "/" and visible ASCII, `*` for a method other than OPTIONS, an :authority that is empty
  or not a host and port, without :authority two Host fields or one so refused, a Content-Length its DATA does not
  match, a pseudo-field or a field so refused in the trailers) is its stream's PROTOCOL_ERROR: what HTTP/1.1's reader
  refuses never reaches a handler over HTTP/2. Against rapid reset (CVE-2023-44487) at most `max_concurrent_streams`
  handlers run, more than four times that waiting ends the connection (Go's rule), and RST_STREAM from the client are
  held to 1000 at once and 33 a second after (nghttp2's). Floods of control frames (10 000 unanswered, the 431s among
  them), of empty frames (1000 in a row) end the connection with ENHANCE_YOUR_CALM.
- **A client that does not read.** The output of a connection not yet written is held to about 1 MB: at that mark
  no new request's handler starts and a handler's DATA waits, until the writer has taken it down to half
  (CVE-2019-9517: a client that opens its windows and sends requests without reading would otherwise have every
  answer gathered). The frames are still read; what the server answers by itself counts against the 10 000 control
  frames. Go bounds the same by making each handler wait for its frame. A client that takes nothing at all is cut by
  `write_idle_timeout` (below).
- **Timeouts.** `idle_timeout` is for a connection without streams. `read_timeout` and `write_timeout` hold each stream
  from its request's head: a request whose body has not come whole by `read_timeout` is reset (RST_STREAM CANCEL: its
  handler's reads fail), a response not whole by `write_timeout` is reset (INTERNAL_ERROR); the connection lives. Go, at
  its ReadTimeout, only closes the handler's body and sends nothing. A stream's limit is its head's time plus the
  timeout, one add that saturates at the end of the clock's count of nanoseconds (an int64, about 292 years from its
  origin), so a timeout of `duration::max()` is never reached, as over HTTP/1.1. A stream that waits for window longer
  than 30 s is reset too, and so is a stream whose handler has waited in a read of its body for `body_idle_timeout` with
  nothing come (RST_STREAM CANCEL, the read fails with `std::errc::timed_out`), checked with the other timeouts up to a
  second late. Two bounds stand beside each other for a client that takes nothing: the wait of a stream for the
  client's window is that fixed 30 s and resets the stream alone, the connection living; `write_idle_timeout` bounds
  the connection's writes to its socket, so a write the socket can take no more of for that long ends the connection
  and every stream on it, each handler's flush failing, and `on_error` gets one line for the connection.
- **The connection's end.** However a connection ends (its client gone, a read or a write that failed,
  [close](close.md), the end of a [shutdown](shutdown.md)), every stream still open is reset for its handler: a read
  of its body in progress fails, and so does every later read and write of the handler, at once. The error says why:
  `io::errc::closed` where the server closed the connection (close, shutdown); the error of the server's write that
  failed where one did (the client gone while the server wrote: the socket's, `std::errc::broken_pipe` or
  `std::errc::connection_reset`; `std::errc::timed_out` at `write_idle_timeout`); `std::errc::connection_reset`
  where the client ended the connection otherwise. Nothing a handler writes after the end is gathered; the
  connection's state goes once its last handler has returned.
- **Conformance.** h2spec 2.6.0 against this server: 146 of 146 over TLS, 145 of 146 on the plain port (the preface
  case above).

## How it works

A connection reads through a buffer of 8 KiB of unmanaged memory, its own, which the collector counts
([collector::statistics](../../../core/collector-statistics.md)' `plain_bytes`): connections let go of with their
buffers bring the collector's cycle as managed memory does. A request head past it grows the buffer by
doubling, never past `max_header_bytes`; the head is copied out whole into the request, and the body is read through
the buffer. When the connection waits for its next request, the buffer's room goes back to 8 KiB and a response
buffer past 64 KiB is given back, and when the connection's work ends (its last exchange done, an error, a client gone
in the middle of a head) the room past 8 KiB is given back at once, not with the connection at the collector's sweep.
A keep-alive connection holds 8 KiB while idle, whatever its largest head or response was.
The check is one compare a request; only a head past 8 KiB pays the allocator again.

Breaking a response off costs on the failure path alone: a handler that returns pays nothing for it over HTTP/1.1,
and over HTTP/2 one more test of whether the head has gone when the response ends. A response broken off drops what
was buffered after its last flush unsent, and the access log counts only the bytes that went.

`write_idle_timeout` costs nothing on a write the socket takes at once. A write that has to wait for the client
moves the deadline of the socket's writes to the earlier of `write_timeout`'s and now plus the bound before its
wait, and back after it: one read of the clock and, on each side of the wait, two atomic stores and two loads, which
keep a write deadline set meanwhile from another task. A response whose deadline the server sets pays one store more.
The connection's one timer of its writes is made at its first write that waits and set again at most once per bound,
never once per wait. Over the pair in memory, the simulated network and an SSH channel a write reads the clock once
at each wait under the bound, and the direction's one timer of the bound is made at its first wait and again at most
once per bound, never once per wait, holding the connection weakly; every write of the pair in memory waits for the
reader's take, so there each reads it at least once. A connection cut is told to `on_error` from the failure
path alone: a response that is not cut asks nothing.

An HTTP/2 connection holds what it carries, not what its limits allow. The read buffer, the streams' tables, the
HPACK tables, the output and a field block's buffers are unmanaged memory the collector counts; a request's body is
managed:

- **The read buffer** is 8 KB. A frame larger than that grows it to the frame, at most the 16 KB
  `SETTINGS_MAX_FRAME_SIZE` the server announces; a peer's frame header is trusted only as far as the bytes that
  came can hold it. The buffer goes back to 8 KB when its reader waits with nothing buffered, so a connection pays
  for that regrowth (one allocation, one copy of what came) only when it was waiting anyway, and when the connection
  ends, not with the connection at the collector's sweep.
- **The streams' tables** grow with the streams open, by doubling, and are given back when the last one ends.
  `max_concurrent_streams` is a limit, not a size: a server that allows 10 000 streams holds no more for an idle
  connection than one that allows 250. A stream allocates nothing in a table that has room.
- **The HPACK tables**, the peer's and ours, grow with their entries, up to 4 KB of fields each (twice that in
  bytes, and 12 bytes of index for each 32), as RFC 7541 sizes them.
- **The output and a field block's buffers** keep at most 64 KB of room between uses. A client that stops reading
  drives the output to about 1 MB (the mark above); that room is given back once it has been written, and a field
  block's after the block. When the connection ends (its client gone, a field block it never ended among it, its
  handlers and writer done), all their room is given back at once, not with the connection at the collector's sweep.
- **A request's body** waits for its handler in a block of the size class of what came (256 B, 1 KB or 4 KB),
  past 4 KB in blocks of 8 KB taken from the worker's pool. A body read whole without a declared length
  ([text](../request/text.md), [bytes](../request/bytes.md)) starts with what has come, at least 512 bytes, and
  doubles as more comes; with a declared length it is read straight into its own string.

An idle HTTP/2 connection after a request holds about 10 KB of unmanaged memory, 8 KB of it the read buffer, besides
its managed objects.

An accepted connection is checked against `max_connections` and, with a share set, its address's
`max_connections_per_address` before its buffer or anything else of it is made: one past either is closed there. The
places of each address are counted in a table of the `serve`'s, a tree ordered by the address under a lock of its
own, never hashed (the addresses come from the peers): a row per address holding a connection, 64 bytes a row, dropped
with the address's last connection, so the table keeps nothing of a client that left and holds at most
`max_connections` rows (640 000 bytes at the default 10 000 connections from as many addresses). With
`max_connections` zero and a share set, the table has no bound but the connections alive; with the share zero, the
default, nothing is counted. A connection's entry and its end each cost O(log rows) comparisons and make or free at
most one row.

## Member objects

The settings, read when [serve](serve.md) is called; a zero timeout is none.

| Member | Description |
|---|---|
| `duration read_header_timeout` | the whole head, from its first byte (Slowloris); `10s` by default, where Go has none |
| `duration read_timeout` | the head and the body; over HTTP/2 the body of each stream from its head. Zero, the default: none; `duration::max()`: a limit never reached, over HTTP/1.1 and HTTP/2 alike |
| `duration write_timeout` | the response, from the end of the head; over HTTP/2 each stream's. Zero, the default: none; `duration::max()`: a limit never reached, over HTTP/1.1 and HTTP/2 alike. Over HTTP/1.1 with `write_idle_timeout` beside it, a write waits until the earlier of the two |
| `duration idle_timeout` | how long a kept connection waits for the next request's first byte; an HTTP/2 connection without streams is closed this long after its last stream ended, whatever frames (PING) come meanwhile; `120s` by default |
| `duration body_idle_timeout` | how long a read of the body waits for its next bytes (slow POST), each read anew; past it the read fails, and the server answers 408 (HTTP/1.1) or resets the stream (HTTP/2). `60s` by default, where Go has none; zero: none |
| `duration write_idle_timeout` | how long a write of the connection waits for the client to take its next bytes, starting again each time the socket can take more of it; past it the write fails with `std::errc::timed_out`, the connection ends, every stream of an HTTP/2 connection with it, and `on_error` is told once; a connection taken over keeps it. A client reading less than its system's step within the bound is cut while it reads; over [connection::in_memory](../../connection/in_memory.md), a [simulated_network](../../simulated_network/README.md) and an SSH channel each byte taken starts it again ([the body and the response](#the-body-and-the-response)). `60s` by default, where Go has none; zero: none |
| `size_t max_header_bytes` | the limit of a head, 431 past it (a head of exactly this size is read); over HTTP/2 the SETTINGS_MAX_HEADER_LIST_SIZE announced. 32 KB by default (Go: 1 MB), zero taken as 1 |
| `uint64_t max_body_bytes` | the limit of a body, 413 past it; zero: none. 32 MB by default |
| `size_t max_connections` | the connections of one `serve` at once; one past them is closed at once. 10 000 by default, where Go has no limit; zero: none |
| `function<void(const string&)> on_error` | told of a handler's exception, an exception of a log or a hook after the response, a field it could not send, a file of the body that could not be read, an accept's failure, a connection `write_idle_timeout` cut (once per connection); a line on stderr when empty, the default; what it throws is dropped |
| `bool http2` | HTTP/2 (RFC 9113, HPACK RFC 7541) for a connection whose TLS agreed on `"h2"` by ALPN; `true` by default |
| `bool h2c` | HTTP/2 by prior knowledge on a plain port, beside HTTP/1.1 (tests, a network of one's own); `false` by default |
| `uint32_t max_concurrent_streams` | HTTP/2: the streams a client may have open, the handlers a connection runs; 250 by default, as Go's, zero taken as 1 |
| `size_t max_connections_per_address` | the connections of one `serve` one peer address holds at once (its remote address without the port, an IPv4-mapped address as its IPv4 address; a Unix socket's connection counted in none); one past them is closed at once, nothing read or sent, as one past `max_connections`. Zero, the default: none |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](server.md) | constructs a server without routes |
| `operator=` | copies another server: the routes and the connections shared, the settings copied; a move is the copy, so a moved-from server is the same server |

#### Routes

| Function | Description |
|---|---|
| [route](route.md) | registers a handler for a pattern |
| [not_found](not_found.md) | registers the handler of what no pattern matches |
| [use](use.md) | adds a middleware around every request |
| [access_log](access_log.md) | a record of every exchange through a logger |

#### Serving

| Function | Description |
|---|---|
| [serve, async_serve](serve.md) | serves the connections of an address or a listener until the server stops |
| [serve_tls, async_serve_tls](serve_tls.md) | serves over TLS on an address |

#### Stopping

| Function | Description |
|---|---|
| [shutdown, async_shutdown](shutdown.md) | stops gracefully: the responses in progress finish |
| [close](close.md) | stops at once |

#### From net::mixin::server

[mixin::server](../../mixin/server/README.md): the forms for a thread, each the `async_` form above waited for; the
pages above say what this server does in them.

| Function | Description |
|---|---|
| [serve](../../mixin/server/serve.md) | serves an address or a listener on the calling thread |
| [serve_tls](../../mixin/server/serve_tls.md) | serves over TLS on the calling thread |
| [shutdown](../../mixin/server/shutdown.md) | ends gracefully, on the calling thread |

## Examples

Routes with a path value, a handler that reads the body, a stream, and the 405 of a path no route of the method
matches; a client of the same program asks:

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("GET /users/{id}", [](net::http::request req, net::http::response_writer w) {
        w.set_header("Content-Type", "text/plain");
        w.write("user " + req.path_value("id") + "\n");
    });
    srv.route("POST /echo", [](net::http::request req,
                               net::http::response_writer w) -> async::task<> {
        auto body = co_await req.async_text();
        if (!body) {
            w.error(net::http::status::bad_request);
            co_return;
        }
        // `*`: write takes a string and bytes alike, and the expected converts to both
        w.write(*body);
    });
    srv.route("GET /events", [](net::http::request, net::http::response_writer w) -> async::task<> {
        w.set_header("Content-Type", "text/event-stream");
        for (int i : range(3)) {
            w.write("data: " + to_string(i) + "\n\n");
            if (!co_await w.async_flush()) {
                co_return;  // the client went away
            }
        }
    });
    net::listener incoming = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(incoming));

    net::http::client web;
    auto base = "http://127.0.0.1:" + to_string(incoming.local_endpoint().port());
    net::http::response user = web.get(base + "/users/42");
    string text = user.text();
    print(text);
    net::http::response echo = web.post(base + "/echo", "text/plain", "echoed\n");
    string echoed = echo.text();
    print(echoed);
    net::http::response events = web.get(base + "/events");
    string stream = events.text();
    println("{}: {} bytes", events.header("Transfer-Encoding"), stream.size());
    net::http::response wrong = web.post(base + "/users/42", "text/plain", "");
    println("{} {}", wrong.status(), wrong.header("Allow"));
    wrong.text();

    srv.shutdown();
    println(serving.wait().error().code() == net::errc::server_closed);
}
```

Output:

```text
user 42
echoed
chunked: 27 bytes
405 GET, HEAD
true
```

HTTP/2 by prior knowledge beside HTTP/1.1 on one plain port, and the hijack an HTTP/2 stream refuses:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.h2c = true;
    srv.route("GET /hello", [](net::http::request req, net::http::response_writer w) {
        w.write("hello over " + req.proto() + "\n");
    });
    srv.route("GET /upgrade", [](net::http::request, net::http::response_writer w) {
        auto taken = w.hijack();
        w.write(taken ? "hijacked\n" : "no hijack: " + taken.error().message() + "\n");
    });
    net::listener incoming = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(incoming));
    auto base = "http://127.0.0.1:" + to_string(incoming.local_endpoint().port());

    net::http::client h2;
    h2.h2c = true;  // the client's HTTP/2 by prior knowledge
    net::http::response hello = h2.get(base + "/hello");
    string text = hello.text();
    print(hello.proto() + ": " + text);
    net::http::response upgrade = h2.get(base + "/upgrade");
    string refused = upgrade.text();
    print(refused);

    net::http::client h1;
    net::http::response old = h1.get(base + "/hello");
    string text1 = old.text();
    print(old.proto() + ": " + text1);

    srv.shutdown();
    println(serving.wait().error().code() == net::errc::server_closed);
}
```

Output:

```text
HTTP/2.0: hello over HTTP/2.0
no hijack: hijack HTTP/2 response: Operation not supported on socket
HTTP/1.1: hello over HTTP/1.1
true
```

A client that asks for a stream and takes none of it: `write_idle_timeout`, set short here, ends the connection, the
handler's flush fails and `on_error` is told once:

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::event told;
    net::http::server srv;
    srv.write_idle_timeout = 200ms;  // 60 s by default
    srv.on_error = [told](const string& line) {
        println("on_error: {}", line);
        told.set();
    };
    srv.route("GET /stream", [](net::http::request, net::http::response_writer w) -> async::task<> {
        for (;;) {
            w.write(string(64 * 1024, 'x'));
            if (auto sent = co_await w.async_flush(); !sent) {
                println("flush timed out: {}", sent.error().is_timeout());
                co_return;
            }
        }
    });
    net::listener incoming = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(incoming));

    // asks, then reads nothing
    net::connection c = net::tcp::connect(incoming.local_endpoint()).value();
    c.write("GET /stream HTTP/1.1\r\nHost: localhost\r\n\r\n");
    told.wait();
    if (auto done = c.close(); !done) println("{}", done.error().message());
    srv.shutdown();
    println(serving.wait().error().code() == net::errc::server_closed);
}
```

Sample output:

```text
flush timed out: true
on_error: a response to GET /stream cut by write_idle_timeout: write tcp 127.0.0.1:58815->127.0.0.1:58816: Operation timed out
true
```

## See also

- [family::server](../../family/server.md): the family it declares
- [request](../request/README.md), [response_writer](../response_writer/README.md): what a handler gets
- [client](../client/README.md): the other side
- [serve](../serve.md), [serve_tls](../serve_tls.md): a directory, or one handler over https, in one call
- [reverse_proxy](../reverse_proxy/README.md): a handler that passes requests on to backends
- [test_server](../test_server/README.md), [response_recorder](../response_recorder/README.md): a server and a handler in a test
- [tls](../../tls/README.md): the listener of https, the identity
- [Benchmarks](../benchmarks.md): the server under load against Go's
- `tests/net/http/limits.cpp` (a peer that takes more than it gives: lengths declared and not sent, chunked framing
  past its data, a body whose bytes stop, an h2c preface cut short, a form past its 10 MB, `max_connections`)
- `tests/net/http/parser.cpp` (every rule of the head, by section, and the smuggling payloads),
  `tests/net/http/server.cpp` (limits, timeouts on the manual clock, shutdown, close, hijack), `tests/net/http/go.cpp`
  (Go's client against this server), `tests/net/http/https.cpp` (this server over TLS against this module's client
  and curl)
- `tests/net/http/h2_server.cpp` (HTTP/2 against Go's client, `tools/h2_oracle.go`, and curl: h2c and TLS, 100
  streams on one connection, bodies both ways, flushes, trailers, the stream timeouts, shutdown),
  `tests/net/http/h2_spec.cpp` (h2spec), `tests/net/http/h2_connection.cpp` (the connection machine by RFC section,
  the attacks)
