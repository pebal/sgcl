[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [channel](README.md)

# sgcl::net::grpc::channel::close

```cpp
void close() const;
```

Closes the channel: the calls in progress are cancelled (their streams reset, their status `cancelled`), the idle
connections closed, and a call made after it ends `cancelled` at once. A connection in use is closed when its last
call has ended. Go's `ClientConn.Close`.

It also ends the channel's work with the [credentials](../../http/credentials.md) of its HTTP client: their bytes are
zeroed and freed at once, or by a call copying them on another thread as that copy ends, and the protection spaces
the client's pool kept for them after a 401 (each with a copy of the password) are dropped and zeroed. A client of
the program that shares the pool and holds the same credentials answers its next 401 again: one more round trip.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the calls in progress and in the protection spaces of the client's pool (256 at most).

## Exceptions

- `std::logic_error` when the handle is empty (default-constructed).
- `std::system_error` when the cancellation of a call must wake a task and start the scheduler's workers and a thread
  cannot be started ([async: The rules](../../../async/README.md#the-rules), 5): it comes after every call in progress
  is cancelled and the idle connections are closed, each woken task queued for the workers' next start; the first
  such error is the one thrown.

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

int main() {
    net::grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", [](net::grpc::context, hello h) {
        return hello{"hello, " + h.name};
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"}).has_value());
    ch.close();
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"}).error().message());
    srv.close();
}
```

Output:

```text
true
CANCELLED: grpc: the channel is closed
```

## See also

- [call_options](../call_options.md): a call's own stop
- [sgcl::net::grpc::channel](README.md)
