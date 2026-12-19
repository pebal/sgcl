[sgcl](../../README.md) › [net](../README.md) › [imap](README.md)

# sgcl::net::imap::change_result

```cpp
#include <sgcl/net/imap/types.h>   // or <sgcl/net/imap.h>

namespace sgcl::net::imap {
    struct change_result {
        uint64_t modseq = 0;
        uint64_t revision_before = 0;
        uint64_t revision_after = 0;
    };
}
```

What a [backend](backend/README.md)'s `store` or `expunge` gives back: the mod-sequence of the change, and the
mailbox's revision just before and just after it, both read under the lock the change held. A server whose copy of the
mailbox was read at `revision_before` takes `revision_after` in as its own: nothing else changed the mailbox between.
Otherwise something came between (a delivery by another program, which a revision read before or after the call would
have taken in unseen), and it reads the mailbox again; so it does for a `revision_after` of 0. A backend without
`revision` returns a plain mod-sequence, or leaves both revisions 0. An append's and a copy's
[stored_message](stored_message.md) carries the same two revisions.

## Member objects

| Member | Description |
|---|---|
| `modseq` | the mod-sequence the change was given |
| `revision_before` | the mailbox's revision just before the change; 0 for none |
| `revision_after` | its revision just after the change; 0 for none, or for "read the mailbox again" |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    mail.append("alice", "INBOX", "Subject: x\r\n\r\ny\r\n");
    net::imap::change_result c = mail.store("alice", "INBOX", {{1, {net::imap::flag::seen}}});
    println("modseq {}, revision {} -> {}", c.modseq, c.revision_before, c.revision_after);
}
```

Output:

```text
modseq 3, revision 2 -> 3
```

## See also

- [stored_message](stored_message.md)
- [backend](backend/README.md)
- [memory_backend](memory_backend/README.md), [maildir_backend](maildir_backend/README.md)
- [sgcl::net::imap](README.md)
