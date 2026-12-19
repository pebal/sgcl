[sgcl](../../../README.md) › [net](../../README.md) › [mqtt](../README.md) › [client](README.md)

# sgcl::net::mqtt::client::disconnect, async_disconnect

```cpp
expected<void, io::error> disconnect() const;
async::task<expected<void, io::error>> async_disconnect() const;
```

DISCONNECT with the reason 0x00, normal: the broker drops the will; then the connection closed and the session ended for this client. The broker keeps the session for its expiry.

`disconnect` waits on the calling thread; a task awaits `async_disconnect`.

## Parameters

None.

## Return value

Nothing; the session's end when it had ended already.

## Complexity

One packet.

## Exceptions

- `disconnect`, `async_disconnect`: `std::logic_error` when the client has no session (default-constructed); `async_disconnect` throws it at the call, before a task exists.
- `disconnect`: `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/mqtt.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::mqtt::broker b;
    b.allow_anonymous = true;  // every client: this program's own, on the loopback
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(b.async_serve(l));
    string url = string::concat("mqtt://", l.local_endpoint().to_string());
    net::mqtt::client c = net::mqtt::client::connect(url).value();
    println("{}", c.disconnect().has_value());
    println("{}", c.is_connected());
    b.close();
    serving.wait();
}
```

Output:

```text
true
false
```

## See also

- [close](close.md)
- [client](README.md)
