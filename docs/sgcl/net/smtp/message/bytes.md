[sgcl](../../../README.md) › [net](../../README.md) › [smtp](../README.md) › [message](README.md)

# sgcl::net::smtp::message::bytes

```cpp
vector<byte> bytes() const;
```

The whole message, wherever the reading is.

## Parameters

None.

## Return value

The bytes.

## Complexity

Constant: the bytes are the message's own, shared.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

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
        println("{}", string(m.bytes()).as_string_view().ends_with("Hi, Bob.\r\n"));
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = string::concat("smtp://", l.local_endpoint().to_string());
    encoding::email sent("alice@example.com", {"bob@example.org"}, "Hello", "Hi, Bob.");
    net::smtp::send(url, sent);
    srv.close();
    serving.wait();
}
```

Output:

```text
true
```

## See also

- [read](read.md)
- [message](README.md)
