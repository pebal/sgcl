[sgcl](../../README.md) › [net](../README.md) › [imap](README.md)

# sgcl::net::imap::stored_message

```cpp
#include <sgcl/net/imap/types.h>   // or <sgcl/net/imap.h>

namespace sgcl::net::imap {
    struct stored_message {
        uint32_t uid = 0;
        vector<string> flags;
        uint64_t modseq = 1;
        time::datetime internal_date;
        uint64_t size = 0;
        uint64_t revision_before = 0;
        uint64_t revision_after = 0;
        uint32_t uid_validity = 0;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

A message as a [backend](backend/README.md) keeps it: its UID, flags, mod-sequence, when it was received and its size.
A backend's `open` gives them in a [mailbox_contents](mailbox_contents.md), its `append` and `copy` give those of the
messages they made; the server keeps them while a session has the mailbox selected. An append and a copy also give the
mailbox's revision just before and just after them, as a [change_result](change_result.md) does (every message of one
copy the same; 0 and 0 in `open`'s messages and from a backend without revisions), and the UIDVALIDITY of the mailbox
they went into: the server tells the sessions of them and answers APPENDUID and COPYUID by it, never by the mailbox the
name has when it reads it after them (made again meanwhile by another program).

## Member objects

| Member | Description |
|---|---|
| `uid` | the UID |
| `flags` | the flags: the system flags first, then the keywords |
| `modseq` | the mod-sequence of its last change |
| `internal_date` | when it was received |
| `size` | its octets |
| `revision_before` | an append's or a copy's: the mailbox's revision just before it; 0 for none |
| `revision_after` | the same just after it; 0 for none, or for "read the mailbox again" |
| `uid_validity` | an append's or a copy's: the UIDVALIDITY of the mailbox it went into; 0 for none (`open`'s messages, a backend that does not give it) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    net::imap::stored_message m = mail.append("alice", "INBOX", "Subject: x\r\n\r\ny\r\n");
    println("UID {}, {} bytes, modseq {}", m.uid, m.size, m.modseq);
}
```

Output:

```text
UID 1, 17 bytes, modseq 2
```

## See also

- [mailbox_contents](mailbox_contents.md), [change_result](change_result.md)
- [memory_backend](memory_backend/README.md)
- [sgcl::net::imap](README.md)
