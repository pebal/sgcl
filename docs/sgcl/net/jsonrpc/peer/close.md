[sgcl](../../../README.md) › [net](../../README.md) › [jsonrpc](../README.md) › [peer](README.md)

# sgcl::net::jsonrpc::peer::close

```cpp
expected<void, io::error> close() const;
```

The connection closed: the calls waiting fail with `io::errc::closed`, the requests being served have their stop tokens stopped.

## Parameters

None.

## Return value

Nothing.

## Complexity

Constant.

## Exceptions

- `std::logic_error` when the handle is empty (default-constructed).
- `std::system_error` when the wake of a waiting task must start the scheduler's workers and a thread cannot be
  started ([async: The rules](../../../async/README.md#the-rules), 5): it comes after the connection is closed, every
  call waiting has failed with `io::errc::closed` and every request being served has its stop token stopped, each
  woken task queued for the workers' next start, and in place of the result.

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
    if (auto done = client.close(); !done) println("{}", done.error().message());
    println("{}", client.call("add", encoding::json::array({1, 2})).error().code() == io::errc::closed);
}
```

Output:

```text
true
```

## See also

- [wait](wait.md)
- [peer](README.md)
