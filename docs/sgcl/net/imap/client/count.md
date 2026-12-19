[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [client](README.md)

# sgcl::net::imap::client::count, async_count

```cpp
expected<size_t, io::error> count(const criteria& c = criteria()) const;                // (1)
async::task<expected<size_t, io::error>> async_count(criteria c = criteria()) const;    // (2)
```

Returns how many messages of the selected mailbox the criteria take: ESEARCH's COUNT (RFC 4731) where the server has
it, no UIDs sent, else the size of a [search](search.md). Only the ESEARCH carrying this command's TAG is taken in:
one of another command in flight or one without a TAG is not.

1. Blocks the calling thread: the exchange runs on the scheduler and the thread waits for it. For a thread of the
   program, never a worker.
2. Returns a task that does the same, for a task to `co_await`.

## Parameters

| Parameter | Description |
|---|---|
| `c` | the criteria; every message by default |

## Return value

The count; or the error, `errc::malformed_response` for a count the server ended OK without an ESEARCH carrying its
TAG (one without a TAG is no answer).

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
    session.select("INBOX");
    println("{} {}", *session.count(), *session.count(net::imap::criteria::unseen()));
    srv.close();
}
```

Output:

```text
1 1
```

## See also

- [search](search.md)
- [sgcl::net::imap::client](README.md)
