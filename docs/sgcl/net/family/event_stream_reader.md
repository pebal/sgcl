[sgcl](../../README.md) › [net](../README.md) › [family](README.md)

# sgcl::net::family::event_stream_reader

```cpp
#include <sgcl/net/family.h>   // or <sgcl/net.h>

namespace sgcl::net::family {
    struct event_stream_reader;  // next(), async_next(), last_event_id(), retry()
}
```

The family of the readers of server-sent events: whatever gives the next event of a stream, `next()` and
`async_next()`, has `last_event_id()` and `retry()`, and declares the family in one line. Its two members answer in
shapes of their own: an [http::event_reader](../http/event_reader/README.md) reads one response's stream, which
ends, and gives none at its end; an [http::event_source](../http/event_source/README.md) reconnects as a browser's
`EventSource` does, never ends, and gives an event or the error it gave up with. The contract admits both shapes, so
a function over either uses what both give alike — `last_event_id()`, an event when there is one — or asks the shape
of each. The family is static: a function over it takes the full class and calls its operations through its own
type.

## Contract

What a function over `const req::declares<net::family::event_stream_reader> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `next()` | `expected<optional<event>, io::error> next() const` (a stream that ends: none at its end) or `expected<event, io::error> next() const` (a source that reconnects) | the next [event](../http/event.md), waited for on the calling thread; or the error | required, one of the two shapes | the stream's: the bytes of one event read |
| `async_next()` | `async::task<…> async_next() const`, a task whose `wait()` gives one of the shapes of `next` | the same, as a task | required | the same |
| `last_event_id()` | `string last_event_id() const`; anything convertible | the id of the last event that had one, what a reconnection sends | required | constant |
| `retry()` | `optional<duration> retry() const` (none where the stream set none) or `duration retry() const` (one always in effect); anything convertible to either | the reconnection time | required | constant |

The contract asks for no `noexcept`.

## Implications

`event_stream_reader` implies nothing and is implied by nothing.

## Provider

None. The two share the names and not a body.

## Value

None. No function of the library keeps "any reader of events".

## The form of a function

- A function over any reader of events takes the full class,
  `const req::declares<net::family::event_stream_reader> auto& r`, and calls `r.next()`, `r.last_event_id()`: the
  class's own members run, and nothing is made at the call. A task takes it by value, a copy of the handle.
- A test checks membership with `static_assert(req::declares<T, net::family::event_stream_reader>)`, and its
  negation for a type outside the family: [http::event_stream](../http/event_stream/README.md), the server's writer
  of events; an [http::response](../http/response/README.md).

## A class of the program

A class joins by the line, `using families = sgcl::families<net::family::event_stream_reader>;`, and the four
members in one of the shapes.

## Satisfied by

- [http::event_reader](../http/event_reader/README.md), [http::event_source](../http/event_source/README.md);
- a class with the line and the four members.

Not by [http::event_stream](../http/event_stream/README.md), the server's writer of events, nor by an
[http::client](../http/client/README.md) or a [response](../http/response/README.md), whose body an `event_reader`
reads, nor by a class with the same methods and no line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

// What any reader of events would send on a reconnection
string resume_from(const req::declares<net::family::event_stream_reader> auto& r) {
    return r.last_event_id().empty() ? "the start" : r.last_event_id();
}

int main() {
    net::http::event_reader events(io::buffer("id: 7\ndata: hi\n\n"));
    auto first = events.next();
    println("{} {}", first.value()->data, resume_from(events));

    println("{} {}", req::declares<net::http::event_reader, net::family::event_stream_reader>,
            req::declares<const net::http::event_source&, net::family::event_stream_reader>);
    println("{} {}", req::declares<net::http::event_stream, net::family::event_stream_reader>,
            req::declares<net::http::response, net::family::event_stream_reader>);
}
```

Output:

```text
hi 7
true true
false false
```

## See also

- [The families of net](README.md)
- [http::event_reader::next](../http/event_reader/next.md), [http::event_source::next](../http/event_source/next.md)
- [http::event](../http/event.md): what an event holds
- [req::declares](../../core/req/declares.md)
