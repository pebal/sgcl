[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md)

# sgcl::net::imap::memory_backend

```cpp
#include <sgcl/net/imap/backend.h>   // or <sgcl/net/imap.h>

namespace sgcl::net::imap {
    class memory_backend {
    public:
        using families = sgcl::families<net::family::imap_backend>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

Mail in memory: users, their mailboxes and messages on the managed heap, gone with the process. For tests and for a
server of a program's own data; the default [backend](../backend/README.md) of a [server](../server/README.md). A
handle of one word, its copies the same mail, safe from many threads. A user is made by [add_user](add_user.md) or by
the first call that names it, with an INBOX; a user without a password logs in only through a server's
`check_password`. A password is kept as a [crypto::secret_text](../../../crypto/secret_text/README.md), whose bytes are
zeroed when the user gets another password and when the store is collected, and is compared through its digest in
constant time; a store that keeps a verifier in place of the password (an argon2 hash, SCRAM's stored keys) is
planned for a later version.

Its methods are the [backend](../backend/README.md)'s, so a program may call them itself: [append](append.md) is the
delivery of a message (an SMTP server's handler's), which wakes the server's idling sessions at once.

## Rules

- **Texts.** A text the store only reads — the user, a mailbox looked up, removed, opened, read, stored to, expunged,
  renamed or copied from, a copy's target — is a [string_view](../../../core/aliases.md), which every text converts to,
  so a literal or a `std::string` is not made a `string` at the call. A text the store keeps — the name
  [create](create.md) makes and its special use, [rename](rename.md)'s new name, the name [subscribe](subscribe.md)
  records, the message [append](append.md) stores, the user of [add_user](add_user.md) and [set_quota](set_quota.md) —
  is a `const string&`: a string is kept as it is, and a literal or another text is made a string once at the call.
- A copy, or a store moved from, is the same store, and [operator==](operator_cmp.md) compares that identity: two stores
  made apart differ. A store takes part in the atomics by its word: `atomic<net::imap::memory_backend>`
  ([atomic](../../../core/atomic-handle/README.md)), or an [atomic_ref](../../../core/atomic_ref-handle/README.md) over
  one, loads, stores, exchanges and compares stores by identity.
- As an [imap::backend](../backend/README.md) — the field of a server, or a value the program keeps — the store has
  its state bound, never the handle object: every backend made of the store or of its copies is the same store
  ([==](../backend/operator_cmp.md)), the copies of the handle and the servers share its mail, and the handle may go
  first.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](memory_backend.md) | constructs an empty store |
| `(destructor)` | drops the handle |
| `operator=` | the handle of another store |
| [add_user](add_user.md) | a user with a password and an INBOX |
| [set_quota](set_quota.md) | limits of a user's storage and messages |

#### The backend's

| Function | Description |
|---|---|
| [append](append.md) | a message added: the delivery |
| [authenticate](authenticate.md) | whether a password is a user's |
| [copy](copy.md) | messages copied into another mailbox |
| [create](create.md) | a mailbox made |
| [expunge](expunge.md) | messages removed |
| [mailboxes](mailboxes.md) | a user's mailboxes |
| [open](open.md) | a mailbox's UIDs, flags, mod-sequences, dates and sizes |
| [quota](quota.md) | a user's usage and limits |
| [read](read.md) | a message's bytes |
| [remove](remove.md) | a mailbox removed |
| [rename](rename.md) | a mailbox renamed |
| [revision](revision.md) | a number that moves with every change |
| [store](store.md) | new flags kept |
| [subscribe](subscribe.md) | a subscription made or removed |
| [uid_validity](uid_validity.md) | a mailbox's UIDVALIDITY |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles are the same store |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    mail.append("alice", "INBOX", "Subject: one\r\n\r\nx\r\n");
    mail.append("alice", "INBOX", "Subject: two\r\n\r\ny\r\n", {net::imap::flag::seen});
    net::imap::mailbox_contents inbox = mail.open("alice", "INBOX");
    for (const net::imap::stored_message& m : inbox.messages) {
        println("{} {} {}", m.uid, m.size, m.flags);
    }
}
```

Output:

```text
1 19 []
2 19 ["\\Seen"]
```

## See also

- [backend](../backend/README.md), [maildir_backend](../maildir_backend/README.md)
- [server](../server/README.md)
- [family::imap_backend](../../family/imap_backend.md): the family of the stores of mail, and what a store of the
  program's has
