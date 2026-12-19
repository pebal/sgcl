[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [client_call](README.md)

# sgcl::net::grpc::client_call\<Req, Resp\>::finish, async_finish

```cpp
expected<void, error> finish() const;                       // (1)
async::task<expected<void, error>> async_finish() const;    // (2)
```

Waits for the call's end and returns its status: nothing for OK, or the [error](../error/README.md) the server
ended it with, or that ended it on the way (the deadline, a cancel, the connection lost, a message that does not
decode). The responses not received by then are dropped, so that the end does not wait for a reader; the
[trailer](trailer.md) is there after it. A second call returns the same.

1. Blocks the calling thread: for a thread of the program, never a worker.
2. The same for a task.

## Parameters

None.

## Return value

The status.

## Complexity

Constant, past the wait.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;

struct hello {
    string name;

    void describe(field_list& f) {
        f.add("name", name).number(1);
    }
};

async::task<expected<void, net::grpc::error>> refuse(net::grpc::context, hello h,
                                                     async::channel<hello> out) {
    co_await out.send(hello{"one"});
    co_return unexpected(net::grpc::error(net::grpc::code::resource_exhausted, "quota"));
}

int main() {
    net::grpc::server srv;
    srv.server_streaming<hello, hello>("/demo.Greeter/Hello", refuse);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto call = ch.server_stream<hello, hello>("/demo.Greeter/Hello", {"Ann"});
    println("{}", call.finish().error().message());  // the one response dropped
    srv.close();
}
```

Output:

```text
RESOURCE_EXHAUSTED: quota
```

## See also

- [response](response.md): the one response and the end
- [trailer](trailer.md)
- [sgcl::net::grpc::client_call](README.md)
