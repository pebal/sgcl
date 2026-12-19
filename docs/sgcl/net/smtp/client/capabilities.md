[sgcl](../../../README.md) › [net](../../README.md) › [smtp](../README.md) › [client](README.md)

# sgcl::net::smtp::client::capabilities

```cpp
vector<string> capabilities() const;
```

The extensions EHLO named (after STARTTLS, the second EHLO), one a line in the server's order: the keyword
upper-cased and its parameters after one space, `"PIPELINING"`, `"SIZE 35882577"`, `"AUTH PLAIN LOGIN"`. A line of
the reply without a keyword names no extension and is left out; the AUTH lines of a server that sends two
(`AUTH=LOGIN` beside `AUTH PLAIN LOGIN`) are one entry, the mechanisms of both. Empty after HELO.

## Parameters

None.

## Return value

The extensions, each with its parameters; an empty vector for a server that took only HELO.

## Complexity

Linear in the number of extensions and their bytes: a vector and a string per extension, made at each call.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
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
    for (const string& e : c.capabilities()) {
        println("{}", e);
    }
    c.quit();
    srv.close();
    serving.wait();
}
```

Output:

```text
PIPELINING
SIZE 33554432
8BITMIME
SMTPUTF8
ENHANCEDSTATUSCODES
CHUNKING
BINARYMIME
DSN
HELP
```

## See also

- [has](has.md), [extension](extension.md)
- [client](README.md)
