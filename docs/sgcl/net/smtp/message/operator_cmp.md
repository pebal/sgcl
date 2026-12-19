[sgcl](../../../README.md) › [net](../../README.md) › [smtp](../README.md) › [message](README.md)

# sgcl::net::smtp::operator== (sgcl::net::smtp::message)

```cpp
friend bool operator==(const message& a, const message& b) noexcept;
```

Whether `a` and `b` are handles of one message: a copy equals its original and reads on where the other stopped,
two messages a server received apart differ, also of the same bytes, and two that hold none are equal. The bytes are
not compared.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the messages |

## Return value

`true` for the same message, and for two that hold none.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::smtp::server srv;
    srv.handle([](net::smtp::message m) {
        net::smtp::message copy = m;
        println("{} {}", copy == m, m == net::smtp::message());
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = string::concat("smtp://", l.local_endpoint().to_string());
    encoding::email sent("alice@example.com", {"bob@example.org"}, "Hello", "Hi, Bob.");
    net::smtp::send(url, sent);
    println("{}", net::smtp::message() == net::smtp::message());
    srv.close();
    serving.wait();
}
```

Output:

```text
true false
true
```

## See also

- [(constructor)](message.md)
- [message](README.md)
