[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md)

# sgcl::net::grpc::client_call\<Req, Resp\>

```cpp
#include <sgcl/net/grpc/channel.h>   // or <sgcl/net/grpc.h>

namespace sgcl::net::grpc {
    template<class Req, class Resp>
    class client_call;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::grpc::client_call` is a streaming gRPC call in progress, its two directions as
[async channels](../../../async/channel/README.md) of messages: the program sends its requests on
[requests](requests.md) and closes it to end its side, receives the server's messages on [responses](responses.md),
which the call closes at its end, and takes the end — OK or the [error](../error/README.md) — from
[finish](finish.md). Go gives the same as a stream with `Send`, `Recv` and `CloseSend`; here the channels are the
library's own, so a call's messages take part in a [select](../../../async/select.md) beside a timer or another
call's. A [channel](../channel/README.md)'s [server_stream](../channel/server_stream.md),
[client_stream](../channel/client_stream.md) and [bidi_stream](../channel/bidi_stream.md) make one.

## Rules

- A call made by the default constructor holds none (`!call`), nor does a copy of one, nor one moved from it (a move
  copies the word): `operator bool` works on it, and every other operation throws `std::logic_error` at the call, an
  async form before its task is made.
- A handle of one word: a copy is the same call. A call dropped unfinished runs to its end on the scheduler; the
  responses nobody receives hold it, as an unread channel holds its sender, until [finish](finish.md) or
  [cancel](cancel.md).
- The channels hold a few messages each; a send waits while the server reads slower, a read of the call waits while
  the program receives slower, and HTTP/2's flow control carries the waits to the other side.
- The end closes both channels: a send after it fails, a receive gives `nullopt` once the messages that came are
  taken. The server may end the call while [requests](requests.md) is still open (its handler returned, its deadline
  passed): the status comes then, as with Go's client, and the requests not yet read are dropped.
- A request sent on [requests](requests.md) is framed, one at a time, in unmanaged memory that the collector counts
  ([collector::statistics](../../../core/collector-statistics.md)' `plain_bytes`): its encoded bytes (compressed,
  where the channel compresses) and a 5-byte prefix, given back once the connection has taken its last byte. A call
  that ends in the middle of one (the server's status before it read the message, the stream reset) gives that one
  back at the end of its HTTP/2 exchange, not at the collector's sweep of the call.

## Template parameters

| Parameter | Description |
|---|---|
| `Req` | the type of the requests: a struct with `describe` for protobuf, or `vector<byte>` |
| `Resp` | the type of the responses, the same way |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](client_call.md) | a handle that holds no call; a copy |

#### Messages

| Function | Description |
|---|---|
| [requests](requests.md) | the channel of the program's requests |
| [responses](responses.md) | the channel of the server's messages |
| [response, async_response](response.md) | the one response of a call whose client streams, and the end |

#### The end

| Function | Description |
|---|---|
| [finish, async_finish](finish.md) | the status the call ended with |
| [cancel](cancel.md) | the call cancelled |

#### Observers

| Function | Description |
|---|---|
| [header, async_header](header.md) | the metadata of the response's head |
| [trailer](trailer.md) | the metadata of the trailer, after the end |
| [operator bool](operator_bool.md) | checks whether the handle holds a call |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

struct tick {
    int32_t n = 0;

    void describe(field_list& f) {
        f.add("n", n).number(1);
    }
};

async::task<expected<void, net::grpc::error>> ticks(net::grpc::context ctx, tick,
                                                    async::channel<tick> out) {
    for (int32_t i = 1; !ctx.stop().stop_requested(); ++i) {
        if (!co_await out.send(tick{i})) {
            break;
        }
        co_await async::sleep(10ms);
    }
    co_return expected<void, net::grpc::error>();
}

async::task<> first_three(net::grpc::channel ch) {
    auto call = ch.server_stream<tick, tick>("/demo.Clock/Ticks", {});
    auto in = call.responses();
    for (int i : range(3)) {
        optional<tick> t;
        co_await async::select(in.on_receive([&](optional<tick> m) { t = m; }),
                               async::timeout(1s, [] {}));
        println("tick {}", t ? t->n : -1);
    }
    call.cancel();
    auto end = co_await call.async_finish();
    println("{}", net::grpc::to_string(end.error().code()));
}

int main() {
    net::grpc::server srv;
    srv.server_streaming<tick, tick>("/demo.Clock/Ticks", ticks);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    async::spawn(first_three(ch)).wait();
    srv.close();
}
```

Output:

```text
tick 1
tick 2
tick 3
CANCELLED
```

## See also

- [channel](../channel/README.md): the calls made
- [server](../server/README.md): the handlers of the other side
- [async::channel](../../../async/channel/README.md), [async::select](../../../async/select.md)
- [sgcl::net::grpc](../README.md)
