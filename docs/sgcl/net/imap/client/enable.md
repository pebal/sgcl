[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [client](README.md)

# sgcl::net::imap::client::enable, async_enable

```cpp
expected<vector<string>, io::error> enable(const vector<string>& capabilities) const;                // (1)
async::task<expected<vector<string>, io::error>> async_enable(vector<string> capabilities) const;    // (2)
```

Sends ENABLE (RFC 5161): extensions that change how the server speaks turned on. The client enables IMAP4rev2,
UTF8=ACCEPT and QRESYNC (or CONDSTORE) by itself at the connect when the server offers them; this is for others.

1. Blocks the calling thread: the exchange runs on the scheduler and the thread waits for it. For a thread of the
   program, never a worker.
2. Returns a task that does the same, for a task to `co_await`.

## Parameters

| Parameter | Description |
|---|---|
| `capabilities` | the extensions: `"CONDSTORE"`, `"QRESYNC"`, `"UTF8=ACCEPT"` |

## Return value

The extensions the server enabled now (those already on are not named again), or the error:
`std::errc::invalid_argument` for a name holding CR, LF or NUL, or a last name ending in a literal's head (`{5}`),
before anything is sent.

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
#include <sgcl/net/imap.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    mail.append("alice", "INBOX", "From: Bob <bob@example.com>\r\nSubject: Lunch\r\n\r\nNoon?\r\n");
    net::imap::server srv;
    srv.backend = mail;
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));

    net::imap::client::options o;
    o.user = "alice";
    o.password = "secret";
    o.security = net::imap::security::none;   // the loopback, no TLS
    string address = "127.0.0.1:" + to_string(l.local_endpoint().port());
    net::imap::client session = net::imap::client::connect(address, o);
    auto again = session.enable({"QRESYNC"});   // on already, since the connect
    println("{}", again->size());
    srv.close();
}
```

Output:

```text
0
```

## See also

- [capabilities](capabilities.md)
- [sgcl::net::imap::client](README.md)
