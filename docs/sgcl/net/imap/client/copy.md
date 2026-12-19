[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [client](README.md)

# sgcl::net::imap::client::copy, async_copy

```cpp
expected<copy_result, io::error> copy(const sequence_set& uids, const string& mailbox) const;         // (1)
async::task<expected<copy_result, io::error>> async_copy(sequence_set uids, string mailbox) const;    // (2)
```

Sends UID COPY: the messages copied into another mailbox, flags and dates kept.

1. Blocks the calling thread: the exchange runs on the scheduler and the thread waits for it. For a thread of the
   program, never a worker.
2. Returns a task that does the same, for a task to `co_await`.

## Parameters

| Parameter | Description |
|---|---|
| `uids` | the messages |
| `mailbox` | the mailbox to copy to |

## Return value

The UIDs they got there ([copy_result](../copy_result.md), from the tagged COPYUID, else the first untagged one that
reads; empty when the server sent none, or one naming a UID the command did not name or one UID twice, more UIDs than
the command named (`sequence_set::saved()`, the result a search saved, which the client does not keep, as every
message), than the mailbox holds or than it can have (those below the UIDNEXT the server told, and one for each
message come since, whose UIDs may skip numbers)); or the error, `errc::nonexistent` for no such mailbox (TRYCREATE).
For a `*` or `sequence_set::saved()`, nothing but the server's EXISTS and UIDNEXT counts the messages, but the sets are
kept as the ranges the server wrote, never expanded: a server that lies in both makes a result of its few ranges,
not of the UIDs they name.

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
    session.create("Archive");
    session.select("INBOX");
    net::imap::copy_result r = session.copy(1, "Archive");
    println("{} -> {} in Archive", r.source.to_string(), r.destination.to_string());
    println("{}", session.status("INBOX")->messages);
    srv.close();
}
```

Output:

```text
1 -> 1 in Archive
1
```

## See also

- [move](move.md)
- [copy_result](../copy_result.md)
- [sgcl::net::imap::client](README.md)
