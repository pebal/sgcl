[sgcl](../../../README.md) › [net](../../README.md) › [jsonrpc](../README.md)

# sgcl::net::jsonrpc::peer

```cpp
#include <sgcl/net/jsonrpc/peer.h>   // or <sgcl/net/jsonrpc.h>

namespace sgcl::net::jsonrpc {
    class peer
    : public mixin::jsonrpc_caller<peer> {
    public:
        using families = sgcl::families<net::family::jsonrpc_caller>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::jsonrpc::peer` is a connection of JSON-RPC 2.0 over a byte stream or a WebSocket, both ways at once, as
LSP's client and server are: this side's [calls](call.md) go out and wait for their responses, the other side's
requests go to the [options](../peer-options.md)' [methods](../methods/README.md). A connection of
`net::connection` (TCP, a unix socket, a pipe) is framed by LSP's `Content-Length` or by lines; a WebSocket carries
a message of text each.

## Rules

- A handle of one word: a copy is the same connection; calls may come from any task at once.
- A peer made by the default constructor holds none (`!p`), nor does a copy of one, nor one moved from it (a move
  copies the word): `operator bool` and `==` work on it, and every other operation throws `std::logic_error` at the
  call, an async form before its task is made.
- A task of the module reads the connection: responses go to their calls, requests to the methods (a method that
  answers at once on that task, one that waits in a task of its own). Requests to methods that wait, and batches,
  are served at most the options' `max_in_flight` at once, a batch counting as one; one past it is answered at once
  with the error -32000 "Server busy" (each call of a batch so) and not served. The reader never waits for a place,
  so a method that calls the other side back cannot deadlock it.
- A method of the program's that throws, one of [add](../methods/add.md), [add_task](../methods/add_task.md) or
  [add_notification](../methods/add_notification.md), ends that request alone: the request is answered -32603
  "Internal error" (a notification nothing; a batch each of its requests so, once the batch's methods still running
  have ended), its place of `max_in_flight`, where it holds one, is given back, the options' `on_error` is told once,
  with the method's name and the exception's `what()`, and the peer goes on serving. Nothing of the exception's text
  reaches the other side, and nothing reaches [on_unhandled](../../../async/on_unhandled.md). A method reports a
  failure through its result, an error object; a throw is a defect of the program, as an HTTP handler's is.
- After [close](close.md), the other side's close or a failure of the connection, every call fails with the error
  that ended it; [wait](wait.md) says when that happens.
- A peer takes part in the atomics by its word ([atomic](../../../core/atomic-handle/README.md)),
  `atomic<net::jsonrpc::peer>`, compared by identity.

## How it works

On a byte stream (TCP, a pipe) the messages are cut by the [framing](../framing.md) as the bytes arrive, read in blocks
of 16 KiB. The connection is read without a coroutine frame a read: the link tries the read and awaits the connection's
readiness in the read's own frame, the waiting way only over a transport that cannot be tried, so a message costs its
string however the other side cuts its bytes. The search for a message's end goes on where the last read left it, so a
message of n bytes is searched once, O(n), whatever the number of reads. A Content-Length body that has not come whole
is read into the message's own string, grown as its bytes arrive (at most 64 KiB past them, doubling, never past the
declared length): a peer that declares a large body and sends nothing costs 64 KiB, and the body is not copied out of a
buffer. A message that came whole in the buffer, and a line, is copied out once. The buffer keeps 64 KiB between
messages, the room of a larger one given back once it is read out, and all of it when the reading ends (the other side
gone, an error, a message refused). It is unmanaged memory that the collector counts
([collector::statistics](../../../core/collector-statistics.md)' `plain_bytes`), freed by the link itself and not
by a sweep wherever the reading ends: a peer the program lets go of while the other side is in the middle of a
message (up to `max_message`) leaves it to the sweep as counted memory, which starts the collector's cycles as
managed memory would, never as memory the collector does not see. A message past 64 KiB is written as it is, behind its
head (two writes), not copied after it; a shorter one is written with its head in one write. On a WebSocket a message is
one text message.

## Member types

| Type | Definition |
|---|---|
| [options](../peer-options.md) | the framing, the methods served, the cancel method, the size limit, the requests served at once, the methods' exceptions told |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](peer.md) | no connection, or a copy of one |
| `(destructor)` | drops the handle |
| `operator=` | the handle of another connection |
| [connect](connect.md) | JSON-RPC over a connection or a WebSocket |
| [call, async_call](call.md) | a call and its result |
| [batch, async_batch](batch.md) | several in one message |
| [wait, async_wait](wait.md) | until the connection ends |
| [close](close.md) | the connection closed |
| [operator bool](operator_bool.md) | whether the handle holds a connection |
| [operator==](operator_cmp.md) | whether two handles are the same connection |

#### From net::mixin::jsonrpc_caller

[mixin::jsonrpc_caller](../../mixin/jsonrpc_caller/README.md): the form of notify for a thread, over the peer's own
`async_notify`; the peer declares the family of the callers ([family::jsonrpc_caller](../../family/jsonrpc_caller.md))
in its own line.

| Function | Description |
|---|---|
| [notify, async_notify](../../mixin/jsonrpc_caller/notify.md) | a notification, written on the stream: `notify` the provider's, `async_notify` the peer's own |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/jsonrpc.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::jsonrpc::methods m;
    m.add("add", [](const encoding::json& p) -> expected<encoding::json, net::jsonrpc::error> {
        return encoding::json(p[0].as_int(0) + p[1].as_int(0));
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto accepted = async::spawn(l.async_accept());
    net::connection near = net::tcp::connect(l.local_endpoint().to_string()).value();
    net::jsonrpc::peer::options o;
    o.methods = m;
    net::jsonrpc::peer server = net::jsonrpc::peer::connect(accepted.wait().value(), o);
    net::jsonrpc::peer client = net::jsonrpc::peer::connect(near);
    println("{}", client.call("add", encoding::json::array({2, 3})).value().to_string());
    auto missing = client.call("subtract", encoding::json::array({2, 3}));
    println("{}", missing.error().code() == net::jsonrpc::errc::method_not_found);
    if (auto done = client.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
5
true
```

## See also

- [methods](../methods/README.md)
- [client](../client/README.md)
- [mixin::jsonrpc_caller](../../mixin/jsonrpc_caller/README.md): the family of the callers
