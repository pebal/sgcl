[sgcl](../../../README.md) › [net](../../README.md) › [smtp](../README.md) › [client](README.md)

# sgcl::net::smtp::client::verify, async_verify

```cpp
expected<reply, io::error> verify(string_view address) const;                       // (1)
async::task<expected<reply, io::error>> async_verify(string_view address) const;    // (2)
```

VRFY: what the server says of an address (RFC 5321 §3.5.1). Most servers answer 252, "cannot verify, but will try", and do not tell who is there. An address holding a control (CR, LF, NUL, ESC, …), which would write a command of its own, is refused before anything is sent.

`verify` waits on the calling thread; a task awaits `async_verify`. The address is read where it lies, as a
[string_view](../../../core/aliases.md), which every text converts to: (2) builds the VRFY command of it at the call,
before the task starts, so nothing of the caller's is read once the call returns.

## Parameters

| Parameter | Description |
|---|---|
| `address` | the address or name asked about |

## Return value

The [reply](../reply/README.md) when it is positive; a refusal is the error `smtp_reply`; `EINVAL` for an address holding a control, nothing sent.

## Complexity

One round trip.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task is
  made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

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
    println("{}", c.verify("bob@example.org")->code);
    c.quit();
    srv.close();
    serving.wait();
}
```

Output:

```text
252
```

## See also

- [client](README.md)
