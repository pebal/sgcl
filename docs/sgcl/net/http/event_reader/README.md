[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md)

# sgcl::net::http::event_reader

```cpp
#include <sgcl/net/http/events.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class event_reader {
    public:
        using families = sgcl::families<net::family::event_stream_reader>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::event_reader` reads the events of a stream of Server-Sent Events as they come, over a response's
body or any reader: [next](next.md) gives the next [event](../event.md), parsed as the WHATWG HTML Standard interprets
the event stream (§9.2.6). Go's standard library has no reader of it; a browser's `EventSource` is a reader with
reconnection, which is [event_source](../event_source/README.md) here.

A handle of one word: copies are the same reader. It holds 16 KB of the stream at a time and the event being read,
bounded by `max_event_bytes`.

## Rules

- **Lines** end in CRLF, LF or CR alone, a CR at the end of what came waiting to see whether an LF follows; a byte
  order mark at the start of the stream is dropped.
- **Fields**: `event` (the type of the next event), `data` (a line of it), `id` (the last event id from the next
  empty line on, kept across events; one with NUL ignored), `retry` (the reconnection time in milliseconds, ASCII
  digits alone); any other field is ignored, a line that starts with `:` is a comment, a line without a colon is a
  field with an empty value, and one space after the colon is dropped.
- **Dispatch**: an empty line ends an event and copies the last `id` field read into the last event id, also when no
  event is given; one with no data is not given, its type dropped. The type is `message` when none was given; the id
  the last event id at its dispatch. A `retry` is taken when it is read, with data or without, also in a block that
  the end of the stream, a failed read or the limit cut. The bytes are given as they came: the standard's decoding of
  invalid UTF-8 into U+FFFD is the program's to do.
- **What the reader shows**: [last_event_id](last_event_id.md) and [retry](retry.md) as of the events
  [next](next.md) gave, never what the reader parsed ahead: the last event id of the event given, and once next gave
  the end, the stream's last event id there.
- **The end**: `nullopt`; an event the end cut is dropped. An event or a line past `max_event_bytes` (1 MB by default)
  is `net::errc::body_too_large`; an error is kept.
- A handle of one word: a copy is the same reader and equal to it ([operator==](operator_cmp.md)), and a move copies
  the word, so a moved-from handle is still the reader. It takes part in the atomics by its word
  ([atomic](../../../core/atomic-handle/README.md)), `atomic<net::http::event_reader>`, compared by identity.
- A reader without a stream (default-constructed) answers [operator bool](operator_bool.md) with `false` and `==`;
  every other operation throws `std::logic_error` at the call, an async form before its task is made.

## How it works

The body is read in blocks of 16 KiB and parsed as it comes; the events a block completes wait in a queue, a vector,
until [next](next.md) takes them: once all are given it is cleared and keeps its room for the next block's events, so a
stream that gives one event a read costs the queue nothing an event. The room is bounded by the block, not by the
stream: the smallest event, `data` and an empty line, is 6 bytes, so a block of 16 KiB completes at most 2731 events (one
begun in the block before), and the queue's buffer for them is at most 3640 slots of 72 bytes, 256 KiB, kept for the
stream's life. A line
is gathered until its end, an event's data until its empty line, each bounded by `max_event_bytes`, in unmanaged
memory the collector counts ([collector::statistics](../../../core/collector-statistics.md)' `plain_bytes`): the room
past 64 KB goes back where a line or an event ends, all of it at the end of the reading (the stream's end, a failure,
an event past the limit), and a reader the program lets go of inside an event leaves it to the collector's sweep,
counted meanwhile, so that readers let go of bring the collector's cycle as managed memory does. An event given is
copied out at its size. Where a block
without data set a retry, the queue holds a marker in its place, one for a run of such blocks, which next takes on the
way without giving an event; a marker costs at most 72 bytes in the queue, and only a `retry` block makes one. The
reader's last event id is the id of the event next gave, and once next gave the end or a failure, the one the stream had
set where the parsing stopped. The last event id is made once, when an `id` field changes it, and every event after
shares it: an event costs its type and its data, with no allocation for the id.

## Member objects

| Name | Description |
|---|---|
| `default_max_event_bytes` | `static constexpr size_t default_max_event_bytes = size_t(1) << 20;` the default limit of an event and of a line |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](event_reader.md) | a reader of a body, of a response, or none |
| [next, async_next](next.md) | the next event |
| [last_event_id](last_event_id.md) | the stream's last event id, as of the events given |
| [retry](retry.md) | the reconnection time the stream set, as of the events given |
| [operator bool](operator_bool.md) | whether there is a stream |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same reader |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    string stream = "\xEF\xBB\xBF" "data: YHOO\ndata: +2\ndata: 10\n\n"
                    "event: add\rdata: 73857293\r\r";
    net::http::event_reader events(io::reader(make_tracked<io::buffer>(stream)));
    while (auto e = events.next()) {
        if (!*e) {
            break;
        }
        println("{}: {}", (*e)->type, (*e)->data);
    }
}
```

Output:

```text
message: YHOO
+2
10
add: 73857293
```

## See also

- [event](../event.md): what it gives
- [event_source](../event_source/README.md): a reader that reconnects
- [event_stream](../event_stream/README.md): the server's side
- The WHATWG HTML Standard §9.2.6; `tests/net/http/events.cpp`, `tests/net/http/fuzz/http_events_fuzz.cpp`
- [family::event_stream_reader](../../family/event_stream_reader.md): the family of the readers of events
