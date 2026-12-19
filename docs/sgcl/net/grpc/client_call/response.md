[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [client_call](README.md)

# sgcl::net::grpc::client_call\<Req, Resp\>::response, async_response

```cpp
expected<Resp, error> response() const;                       // (1)
async::task<expected<Resp, error>> async_response() const;    // (2)
```

For a call whose client streams: closes the [requests](requests.md) channel when it is still open (the end of the
client's side), takes the one response and waits for the end. The error of the end wins over the response; a call
that ended OK without a response is `internal`.

1. Blocks the calling thread: for a thread of the program, never a worker.
2. The same for a task.

## Parameters

None.

## Return value

The response, or the call's error.

## Complexity

Constant, past the wait.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;

struct number {
    int64_t value = 0;

    void describe(field_list& f) {
        f.add("value", value).number(1);
    }
};

async::task<expected<number, net::grpc::error>> count_them(net::grpc::context,
                                                           async::channel<number> in) {
    number n;
    while (co_await in.receive()) {
        ++n.value;
    }
    co_return n;
}

async::task<> upload(net::grpc::channel ch) {
    auto call = ch.client_stream<number, number>("/demo.Math/Count");
    for (int i : range(5)) {
        co_await call.requests().send(number{i});
    }
    auto r = co_await call.async_response();
    println("{} received", r->value);
}

int main() {
    net::grpc::server srv;
    srv.client_streaming<number, number>("/demo.Math/Count", count_them);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    async::spawn(upload(ch)).wait();
    srv.close();
}
```

Output:

```text
5 received
```

## See also

- [channel::client_stream](../channel/client_stream.md)
- [finish](finish.md)
- [sgcl::net::grpc::client_call](README.md)
