[sgcl](../../README.md) › [net](../README.md) › [imap](README.md)

# sgcl::net::imap::copy_result

```cpp
#include <sgcl/net/imap/types.h>   // or <sgcl/net/imap.h>

namespace sgcl::net::imap {
    struct copy_result {
        uint32_t uid_validity = 0;
        sequence_set source;
        sequence_set destination;

        optional<uint32_t> destination_of(uint32_t uid) const noexcept;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

What the server answered a COPY or a MOVE (UIDPLUS's COPYUID, RFC 4315): the destination's UIDVALIDITY and the two
[sequence sets](sequence_set/README.md) of UIDs as the server wrote them, in pairs: the n-th UID of `source`, its
ranges taken in their order and each ascending, became the n-th UID of `destination`. Empty when the server gave no
COPYUID.

## How it works

The sets are kept as the ranges the server wrote, never expanded by the client: a copy of `1:*` answered with
`1:100000 1:100000` holds two ranges, 8 bytes each, not 100 000 pairs, so what a server answers costs memory by the
ranges it writes, never by the UIDs they name. The UIDs are made only when the program asks:
`destination_of` finds the new UID of one source UID by walking the ranges of both sets, O(r) for r ranges, with no
allocation; [ranges](sequence_set/ranges.md) gives the ranges in their order, from which the pairs are walked one by
one, and [expand](sequence_set/expand.md) gives the numbers of one set ascending without repeats, which are the
pairs' order when the server wrote its sets ascending.

## Member objects

| Member | Description |
|---|---|
| `uid_validity` | the destination's UIDVALIDITY |
| `source` | the UIDs copied, in the order of the pairs |
| `destination` | the UIDs they got, in the same order |

## Member functions

| Function | Description |
|---|---|
| `destination_of(uid)` | the UID the message of source UID `uid` got (its first place in `source`, if named twice); `nullopt` for a UID `source` does not name, or for sets that hold no such pair: a `*` in a set the program made, only when it stands in a range before the UID's place or in the range of that place (a `*` has no count; one after it is never read), a `$` set, a `destination` too short |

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
    println("{} -> {}", r.source.to_string(), r.destination.to_string());
    println("{} {}", *r.destination_of(1), r.destination_of(2).has_value());
    srv.close();
}
```

Output:

```text
1 -> 1
1 false
```

## See also

- [copy](client/copy.md), [move](client/move.md)
- [sequence_set](sequence_set/README.md)
- [sgcl::net::imap](README.md)
