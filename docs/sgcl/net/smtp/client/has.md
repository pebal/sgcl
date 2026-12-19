[sgcl](../../../README.md) › [net](../../README.md) › [smtp](../README.md) › [client](README.md)

# sgcl::net::smtp::client::has

```cpp
bool has(string_view keyword) const;
```

Whether EHLO named the extension (after STARTTLS, the second EHLO), the keyword compared in any case; a server that
took only HELO names none. [extension](extension.md) gives an extension's parameters, and
[capabilities](capabilities.md) every keyword with its parameters.

## Parameters

| Parameter | Description |
|---|---|
| `keyword` | the keyword (`"PIPELINING"`, `"SIZE"`), any case |

## Return value

`true` when EHLO named it; `false` for an empty keyword, one EHLO did not name, and after HELO.

## Complexity

Linear in the number of extensions.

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
    srv.hostname = "mx.example";
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = string::concat("smtp://", l.local_endpoint().to_string());
    net::smtp::client c = net::smtp::client::connect(url);
    println("{} {} {}", c.has("chunking"), c.has("STARTTLS"), c.has(""));
    c.quit();
    srv.close();
    serving.wait();
}
```

Output:

```text
true false false
```

## See also

- [extension](extension.md), [capabilities](capabilities.md)
- [client](README.md)
