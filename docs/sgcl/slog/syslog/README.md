[sgcl](../../README.md) › [slog](../README.md)

# sgcl::slog::syslog

```cpp
#include <sgcl/slog/syslog.h>   // or <sgcl/slog.h>

namespace sgcl::slog {
    class syslog {
    public:
        using families = sgcl::families<family::handler>;

        friend bool operator==(const syslog& a, const syslog& b) noexcept;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::slog::syslog` is a handler of the module that sends each record as one syslog message: to the machine's own
daemon through its socket ([local](local.md)), or to a remote collector over a connection of the program's
([(constructor)](syslog.md)). The message is RFC 5424's, `<PRI>1 TIMESTAMP HOSTNAME APP-NAME PROCID MSGID SD MSG`, or
RFC 3164's for the local daemons, `<PRI>Mmm dd hh:mm:ss TAG[PID]: MSG`, as Go's `log/syslog` writes it there; its MSG
is the record's message and the module's own text of the attributes after it (`disk almost full free=1024
req.id=7`), or, with an [options](../syslog-options.md)`::structured_data_id`, the attributes as RFC 5424's
structured data. A level becomes a severity: error and up 3, warn 4, info 6, debug and below 7.

The remote transports are connections of [net](../../net/README.md) handed over as an `io::writer`: a TCP or TLS
connection with octet counting (RFC 6587, RFC 5425), or a connected UDP socket, a datagram a write. The module stands
below net, whose HTTP server logs through it, so it opens no network connection itself.

## Rules

- A syslog is a handle: one word, a tracked word to the socket or the writer, which copies share;
  [operator==](operator_cmp.md) says whether two are the same. A move copies the word: the handle moved from is the
  same handler. There is no empty syslog: [local](local.md) and the constructor make the state.
- [close](close.md) ends it for every copy: the local socket closed, the remote writer let go of (the connection
  stays the program's), a record after it counted in [dropped](dropped.md). A handler dropped without `close()`
  keeps its socket until the collector takes the state, once no handle and no logger holds it.
- One record, one write: a datagram to the local socket, from the thread that logs; a write to a remote stream under a
  short lock of the handler's, since a TLS connection does not take writes from many threads at once.
- The attributes, in the text and in the structured data, are the record's as the logger redacted them: a container
  or a document in a value is read with the logger's [options](../options.md)`::redact`, its keys on the list written
  as `[REDACTED]`.
- A write that fails throws nothing: [dropped](dropped.md) counts the messages lost. The local socket is connected
  again when its daemon went away (syslogd or journald restarted), once a failed send, and the message sent again; a
  remote connection that breaks is the program's to make again. A remote write that fails, or comes back short, lets
  the writer go as [close](close.md) does: part of the message may have gone, and a collector would read a frame
  written after it from the middle of the cut one, so that message and every later one are counted in
  [dropped](dropped.md). The handler cannot tell a write that sent nothing from one that sent part: the library's
  streams answer a failed write with a count of 0 however many bytes the system took. A message too large for one
  datagram is dropped and counted, never split and with no new connection: past `INT_MAX` bytes (0x7ffff000 on
  Linux), the most one system call is given, it is refused before the call.
- What a reader of the log or a terminal would act on is never written raw: the controls of the message (a line end,
  ESC, the C1 controls, DEL, the line separators and the controls of bidirectional text) are written as `\xHH`, so
  that a message cannot forge a record of its own for a reader that splits at a line end; a structured value's the
  same, its backslash then escaped as RFC 5424 says. The attributes in the text are quoted as the text handler's.
- The header's names are printable US-ASCII without a space: another byte of APP-NAME, HOSTNAME or RFC 3164's TAG
  is written as `_` (for the TAG `:`, `[` and `]` too), APP-NAME cut at 48 characters, HOSTNAME at 255, the TAG at
  32, and `-` for one left empty.
- A syslog takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<slog::syslog>`, compared by identity.

## Member types

| Type | Definition |
|---|---|
| [facility](../syslog-facility.md) | the facility of a message, RFC 5424's numbers |
| [format](../syslog-format.md) | RFC 5424, RFC 3164, or the one the transport wants |
| [options](../syslog-options.md) | the facility, the names, the format and the framing |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](syslog.md) | constructs a handler over a connection to a remote server |
| [local](local.md) | constructs a handler over the machine's syslog socket |
| `(destructor)` | lets go of the handle; a socket not closed by `close()` is closed by the collector once no handle holds it |

#### Records

| Function | Description |
|---|---|
| [handle](handle.md) | sends a record as one message |
| [dropped](dropped.md) | the messages whose write failed, or that came after the close |
| [close](close.md) | no more messages: the local socket closed, the remote writer let go of |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    io::buffer collector;  // a connection to a collector, here a buffer
    slog::logger log(slog::syslog(collector, {.app_name = "api", .hostname = "web-1"}));
    log.warn("disk almost full", "free", 1024);
    string m = collector.text();
    println("{}", m.substr(0, 4));
    println("{}", m.substr(m.find(" web-1")));
}
```

Sample output:

```text
<12>
 web-1 api 41022 - - disk almost full free=1024
```

## See also

- [family::handler](../family/handler.md): the family it declares
- [journald](../journald/README.md): systemd's journal
- [options](../syslog-options.md), [facility](../syslog-facility.md), [format](../syslog-format.md)
- [handler](../handler/README.md): what a logger takes
