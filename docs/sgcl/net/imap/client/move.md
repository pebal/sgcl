[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [client](README.md)

# sgcl::net::imap::client::move, async_move

```cpp
expected<copy_result, io::error> move(const sequence_set& uids, const string& mailbox) const;         // (1)
async::task<expected<copy_result, io::error>> async_move(sequence_set uids, string mailbox) const;    // (2)
```

Sends UID MOVE (RFC 6851): the messages moved into another mailbox. To a server without MOVE: COPY, then STORE
`\Deleted` and UID EXPUNGE of them.

1. Blocks the calling thread: the exchange runs on the scheduler and the thread waits for it. For a thread of the
   program, never a worker.
2. Returns a task that does the same, for a task to `co_await`.

## Parameters

| Parameter | Description |
|---|---|
| `uids` | the messages |
| `mailbox` | the mailbox to move to |

## Return value

The UIDs they got there; or the error.

## Complexity

One round trip, three without MOVE.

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
    session.create("Archive");
    session.select("INBOX");
    net::imap::copy_result r = session.move(1, "Archive");
    println("{} -> {}", r.source.to_string(), r.destination.to_string());
    println("{}", session.mailbox().exists);
    srv.close();
}
```

Output:

```text
1 -> 1
0
```

## See also

- [copy](copy.md)
- [sgcl::net::imap::client](README.md)
