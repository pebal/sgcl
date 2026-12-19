[sgcl](../../../README.md) › [net](../../README.md) › [smtp](../README.md) › [message](README.md)

# sgcl::net::smtp::message::read, async_read

```cpp
expected<size_t, io::error> read(span<byte> buffer) const;                               // (1)
async::task<expected<size_t, io::error>> async_read(const slice<byte>& buffer) const;    // (2)
```

The next bytes of the message into `buffer`; 0 at its end. Nothing waits: the message is in memory.

1. On this thread or in a task: the bytes are copied from the message into the caller's memory, of which nothing
   is kept once it returns.
2. The same as a task, for code written over `async_read`.

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | where the bytes go: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice); (2) a slice — a `vector<byte>` converts to it |

## Return value

How many bytes; 0 at the end, and for an empty `buffer`.

## Complexity

Linear in the bytes given.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.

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
        vector<byte> head(8);
        size_t n = *m.read(head);
        println("{}", string(head.as_slice().first(n)));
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

Sample output:

```text
Date: Mo
```

## See also

- [bytes](bytes.md)
- [message](README.md)
