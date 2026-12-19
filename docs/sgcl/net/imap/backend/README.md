[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md)

# sgcl::net::imap::backend

```cpp
#include <sgcl/net/imap/backend.h>   // or <sgcl/net/imap.h>

namespace sgcl::net::imap {
    class backend {
    public:
        using families = sgcl::families<net::family::imap_backend>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

The store of a [server](../server/README.md), its field `backend`, and of a
[pop3::server](../../pop3/server/README.md), held as a value: a [memory_backend](../memory_backend/README.md), a
[maildir_backend](../maildir_backend/README.md), or a store of the program's own — a database, a store of another
service — that declares [net::family::imap_backend](../../family/imap_backend.md) and has the operations below. It is
the family's interface value, with nothing to derive from and nothing virtual: a `tracked_ptr` of what keeps the
store, a pointer to it and a table of its operations made once per type, as [io::reader](../../../io/reader/README.md)
holds a reader. The server asks it for the users' mailboxes and messages and does the rest of IMAP over them: sequence
numbers, the notifications of other sessions, SEARCH, SORT and THREAD, the sections and structures of FETCH. The
operations are members of the value too, so a program may ask the store a server holds; the value is a member of the
family itself.

## Rules

- **Made from.** A [memory_backend](../memory_backend/README.md) or a [maildir_backend](../maildir_backend/README.md)
  has its state bound, never the handle object, whether it is given as an lvalue, a copy or a temporary: every backend
  made of one handle or of its copies is the same store ([==](operator_cmp.md)), and the handle may go before the
  backend. A `tracked_ptr` or a `root_ptr` to a store of the program's is held; a `unique_ptr` from `make_tracked`
  given as a temporary is taken over; a temporary of the program's store is copied into a managed object of its own.
  The default constructor makes a memory_backend of its own.
- **Refused.** An lvalue of a plain store does not bind — a store of the program's on a stack or in a field, a
  `const` one, an lvalue `unique_ptr`, a raw pointer: the constructor for it is deleted, a compile error. A store of
  the program's is made with `make_tracked` and passed as a `tracked_ptr`, or given as a temporary. A class with the
  operations and no `families` line is no store.
- **Empty.** A backend made of a null pointer holds no store (`!b`): only [operator bool](operator_bool.md) and
  [==](operator_cmp.md) may be called on it, and every other operation, the `has_` questions included, throws
  `std::logic_error` at the call. A server refuses one with `std::invalid_argument` when it serves.
- **A copy** is the same store: the three words copied. A field, a capture, a task's parameter or another thread may
  hold a backend: its owner keeps the store, and a cycle through it (the store's object holds the server that holds
  it) is collected. It is not a handle, so no `atomic<net::imap::backend>` exists: a backend shared atomically is
  held in a managed object behind `atomic<tracked_ptr<…>>`. The destructor zeroes the word of the store, so a dead
  slot or frame points at nothing.
- **The methods.** Every method takes the user first; names are UTF-8 with `/` the delimiter, INBOX always written so. A
  text the store only reads — the user, a mailbox looked up, removed, opened, read, stored to, expunged, renamed or
  copied from, a copy's target — is a [string_view](../../../core/aliases.md), which every text converts to, so a
  literal or a `std::string` is not made a `string` at the call. A text the store may keep — the name `create` makes and
  its special use, `rename`'s new name, the name `subscribe` records, the message `append` stores — is a
  `const string&`, so a store keeping it shares the caller's string; a store may take it as a view too, as a
  [maildir_backend](../maildir_backend/README.md), which keeps none, does. Messages are kept in ascending order of UID,
  UIDs given by the backend (UIDNEXT never going back), a mod-sequence given to every change (one per call, the
  mailbox's highest growing with each). Errors are [errc](../errc.md)'s, answered by the server with their response
  codes. The optional ones are found where the class has them: [has_authenticate](has_authenticate.md),
  [has_revision](has_revision.md), [has_copy](has_copy.md), [has_quota](has_quota.md) say which, and `authenticate`,
  `revision` or `quota` of a store without one throws `std::logic_error`; a server asks first and goes its own way. An
  optional one that takes `const string&` for a text the store only reads does not compile as a backend: a
  `static_assert` names the operation and the form. `uid_validity` and `copy` of a store without its own are made by the
  value, through `open`, and through `read` and `append`.

| Method | Description |
|---|---|
| `bool authenticate(string_view user, string_view password)` | optional: whether the password is the user's, for a server without `check_password`; the password the bytes the client sent, a view read for the call, which the server zeroes once it has answered; a method taking `const string&` for the user or the password does not compile as a backend, a `static_assert` naming the form |
| `expected<vector<list_entry>, io::error> mailboxes(string_view user)` | the user's mailboxes, their special use and `\Subscribed` in their attributes, names subscribed without a mailbox as `\NonExistent` |
| `expected<void, io::error> create(string_view user, const string& name, const string& special_use)` | a mailbox made; `errc::already_exists`, `errc::cannot` |
| `expected<void, io::error> remove(string_view user, string_view name)` | a mailbox removed, those under it kept; a name that is no mailbox, or one refused, said with imap's `errc` (`errc::nonexistent`, `errc::cannot`); an error of its own (not imap's) for a mailbox listed before the call and no longer after it is taken as a deletion that happened, with something left over: the client's DELETE is OK and the error goes to the server's `on_error` |
| `expected<void, io::error> rename(string_view user, string_view from, const string& to)` | a mailbox and those under it renamed; INBOX's messages into a new mailbox |
| `expected<void, io::error> subscribe(string_view user, const string& name, bool on)` | a subscription made or removed |
| `expected<mailbox_contents, io::error> open(string_view user, string_view name)` | the mailbox: UIDVALIDITY, the next UID, the highest mod-sequence, its messages |
| `uint64_t revision(string_view user, string_view name)` | optional: a number that moves with every change, so that the server reads a mailbox again only when it did; a backend with it gives the revision around each change it makes (below) |
| `expected<uint32_t, io::error> uid_validity(string_view user, string_view name)` | optional: UIDVALIDITY alone (open() otherwise) |
| `expected<string, io::error> read(string_view user, string_view name, uint32_t uid)` | a message's bytes, CRLF line ends; `errc::expunged` |
| `expected<stored_message, io::error> append(string_view user, string_view name, const string& message, const vector<string>& flags, const time::datetime& date)` | a message added: its UID and mod-sequence from the backend, the mailbox's revision around the append, and its UIDVALIDITY (`uid_validity`; 0 when not given) |
| `expected<change_result, io::error> store(string_view user, string_view name, const vector<flag_update>& changes, uint32_t uid_validity)` | new flags kept: the mod-sequence given them and the revision around the change ([change_result](../change_result.md)); a plain `expected<uint64_t, io::error>` mod-sequence from a backend without revisions; `uid_validity` as in expunge (a backend may take the three parameters without it) |
| `expected<change_result, io::error> expunge(string_view user, string_view name, const vector<uint32_t>& uids, uint32_t uid_validity)` | messages removed: the mod-sequence of the removal and the revision around it (or a plain mod-sequence, as store); `uid_validity` (0: any) is the UIDVALIDITY the UIDs are of, and a mailbox of another (deleted and made again since) is left alone, `errc::validity_changed`; a backend may take the three parameters without it (it expunges whatever mailbox has the name) |
| `expected<vector<stored_message>, io::error> copy(string_view user, string_view from, const vector<uint32_t>& uids, string_view to, uint32_t uid_validity)` | optional: messages copied, flags and dates kept, the target's revision around the copy and its UIDVALIDITY in each; `uid_validity` (0: any) is the UIDVALIDITY of `from` the UIDs are of, and a source of another copies nothing, `errc::validity_changed`; a backend may take the four parameters without it; without a copy, read and append, the source's UIDVALIDITY checked against its `open` and its messages then read by the name (a source made again between the two gives the new one's), the copies of a target made again among the appends taken out again (NO [UNAVAILABLE]) |
| `expected<imap::quota, io::error> quota(string_view user)` | optional: the user's usage and limits (QUOTA offered when there is one) |

- **Threads.** The methods are called from the sessions' tasks, several at once: a backend is safe from many threads.
  They are called on the workers and do not wait for the network (a local disk's calls are made where they are).
- **Changes from outside.** A backend's `revision` lets the server find changes made around it (another process's
  delivery): read again on NOOP and while a session idles, every `poll_interval`. The module's backends also tell a
  server of a change made through their handle at once.
- **The revision around a change.** A backend with `revision` reads it just before and just after each change it
  makes, under the lock the change holds, and gives both back (`revision_before`, `revision_after` of a
  [change_result](../change_result.md) or a [stored_message](../stored_message.md)): the server takes the change in as
  its own only when its copy of the mailbox was read at `before`, and reads the mailbox again when anything else came
  between. An `after` of 0 says "read it again" (something else changed the mailbox during it, such as another
  program's delivery; a Maildir folder changed by another program in `cur/` without the lock cannot be told apart and
  is read at the next change of its revision); 0 and 0, the revision not given, leave the server to read it before and
  after the call, where a change landing right beside the call can go unseen until the next one.

## How it works

A backend is three words: a `tracked_ptr` of what keeps the store, a pointer to the store, and the table of its type's
operations, a constant made once per type. Binding a library's store or a `tracked_ptr` copies one tracked word, with no
allocation; a temporary of the program's store costs one managed object, made once. Each operation is one indirect call
through the table, at most about 2 ns over the store's own method; on a `memory_backend` or a `maildir_backend` the call
also reaches the store through a handle made of its state, about 5–6 ns over the handle's own method in all. A command
does not notice either beside its own work; the operations are compiled once in the library. A text the store only reads
passes through as a view, so a literal or a `std::string` makes no string on the way: a memory_backend's `uid_validity`
from two literals takes about 25 ns on the store and 31 ns through the value (48 and 53 ns when the contract took
`const string&`), and about the same as before with the strings a server's session holds (26 and 32 ns). A store's
`store` and `expunge` are called with the UIDVALIDITY where the class takes it, else without it; a result that is a
plain mod-sequence is turned into a [change_result](../change_result.md) without revisions.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](backend.md) | a memory_backend of its own, or the store given |
| `(destructor)` | zeroes the word of the store and drops the owner |
| `operator=` | copies or moves the words of another backend; the backend moved from holds the same store still |

#### Operations

| Function | Description |
|---|---|
| [mailboxes](mailboxes.md) | the user's mailboxes |
| [create](create.md) | makes a mailbox |
| [remove](remove.md) | removes a mailbox |
| [rename](rename.md) | renames a mailbox and those under it |
| [subscribe](subscribe.md) | makes or removes a subscription |
| [open](open.md) | the mailbox and its messages |
| [uid_validity](uid_validity.md) | the mailbox's UIDVALIDITY |
| [read](read.md) | a message's bytes |
| [append](append.md) | adds a message |
| [store](store.md) | keeps new flags |
| [expunge](expunge.md) | removes messages |
| [copy](copy.md) | copies messages into another mailbox |

#### Optional operations

| Function | Description |
|---|---|
| [has_authenticate](has_authenticate.md) | checks whether the store checks passwords |
| [authenticate](authenticate.md) | whether the password is the user's |
| [has_revision](has_revision.md) | checks whether the store gives revisions |
| [revision](revision.md) | a number that moves with every change of a mailbox |
| [has_expunge_check](has_expunge_check.md) | checks whether the store's expunge checks a UIDVALIDITY |
| [has_copy](has_copy.md) | checks whether the store copies by itself |
| [has_quota](has_quota.md) | checks whether the store has quotas |
| [quota](quota.md) | the user's usage and limits |

#### Observers

| Function | Description |
|---|---|
| [operator bool](operator_bool.md) | checks whether a store is held |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | checks whether two backends hold the same store |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    net::imap::server srv;
    srv.backend = mail;  // the store's state: the server and the handle share the mail

    // the store the server holds, asked by the program through the value
    mail.append("alice", "INBOX", "Subject: hi\r\n\r\nhello\r\n");
    auto inbox = srv.backend.open("alice", "INBOX");
    println("{} {}", inbox.value().messages.size(), srv.backend == net::imap::backend(mail));
    println("{} {}", srv.backend.has_quota(), srv.backend.has_authenticate());
}
```

Output:

```text
1 true
true true
```

## See also

- [net::family::imap_backend](../../family/imap_backend.md): what a store declares and has
- [memory_backend](../memory_backend/README.md), [maildir_backend](../maildir_backend/README.md)
- [server](../server/README.md)
- [stored_message](../stored_message.md), [change_result](../change_result.md),
  [mailbox_contents](../mailbox_contents.md), [flag_update](../flag_update.md)
