[sgcl](../../README.md) › [net](../README.md) › [family](README.md)

# sgcl::net::family::imap_backend

```cpp
#include <sgcl/net/family.h>   // or <sgcl/net.h>, <sgcl/net/imap.h>

namespace sgcl::net::family {
    struct imap_backend;  // mailboxes, create, remove, rename, subscribe, open, read, append, store
                          // and expunge, each with memory_backend's result
}
```

The family of the stores of mail of a server: whatever keeps the users' mailboxes and messages that an
[imap::server](../imap/server/README.md) and a [pop3::server](../pop3/server/README.md) serve, with the operations
below, and declares the family in one line. Its members are the library's two stores,
[imap::memory_backend](../imap/memory_backend/README.md) and [imap::maildir_backend](../imap/maildir_backend/README.md),
every class of the program that declares it — a database, a store of another service — and the value
[imap::backend](../imap/backend/README.md) itself. The server asks the store for the mailboxes and the messages and
does the rest of IMAP over them: sequence numbers, the notifications of other sessions, SEARCH, SORT and THREAD, the
sections and structures of FETCH.

The family is dynamic: a server keeps its store past every call, a store of the program's among them, and asks it
once per command, so it holds it as the value [imap::backend](../imap/backend/README.md) — three words, the store held
by its owner, the operations called through a table of the store's type.

## Contract

What the value's table calls. The operations take the user first; names are UTF-8 with `/` the delimiter, INBOX
always written so; the errors are [errc](../imap/errc.md)'s, answered by the server with their response codes. What
each does is on the pages of [memory_backend](../imap/memory_backend/README.md), whose results the contract asks
for; the rules a store keeps (UIDs, mod-sequences, revisions, threads) are [backend](../imap/backend/README.md)'s.

A text the store only reads — the user, a mailbox looked up, removed, opened, read, stored to, expunged, renamed or
copied from, a copy's target — is passed as a `string_view`, and a member takes it as one: a `string` does not convert
from a view by itself, so a member taking `const string&` there is no member. A text the store may keep — the name
`create` makes and its special use, `rename`'s new name, the name `subscribe` records, the message `append` stores —
is passed as a `string`, so a store taking `const string&` keeps the caller's string as it is; it may take
`string_view` instead, as [imap::maildir_backend](../imap/maildir_backend/README.md) does, which keeps none in memory.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `mailboxes(user)` | `expected<vector<list_entry>, io::error> mailboxes(string_view user)`; anything convertible | the user's mailboxes, their special use and subscriptions | required | the store's |
| `create(user, name, special_use)` | `expected<void, io::error> create(string_view, const string&, const string&)`; anything convertible | a mailbox made | required | the store's |
| `remove(user, name)` | `expected<void, io::error> remove(string_view, string_view)`; anything convertible | a mailbox removed | required | the store's |
| `rename(user, from, to)` | `expected<void, io::error> rename(string_view, string_view, const string&)`; anything convertible | a mailbox and those under it renamed | required | the store's |
| `subscribe(user, name, on)` | `expected<void, io::error> subscribe(string_view, const string&, bool)`; anything convertible | a subscription made or removed | required | the store's |
| `open(user, name)` | `expected<mailbox_contents, io::error> open(string_view, string_view)`; anything convertible | the mailbox: UIDVALIDITY, the next UID, the highest mod-sequence, its messages | required | the store's |
| `read(user, name, uid)` | `expected<string, io::error> read(string_view, string_view, uint32_t)`; anything convertible | a message's bytes | required | the store's |
| `append(user, name, message, flags, date)` | `expected<stored_message, io::error> append(string_view, string_view, const string&, const vector<string>&, const time::datetime&)`; anything convertible | a message added, its UID and mod-sequence | required | the store's |
| `store(user, name, changes, uid_validity)` | `expected<change_result, io::error> store(string_view, string_view, const vector<flag_update>&, uint32_t)`, or the form without `uid_validity`; or a result convertible to `expected<uint64_t, io::error>`, a plain mod-sequence | new flags kept; the form with `uid_validity` is called where the class has it | required, one form | the store's |
| `expunge(user, name, uids, uid_validity)` | `expected<change_result, io::error> expunge(string_view, string_view, const vector<uint32_t>&, uint32_t)`, or the form without `uid_validity`; or a plain mod-sequence | messages removed, the same way | required, one form | the store's |

Optional, each taken where the class has it, else the value's way ([backend](../imap/backend/README.md)):

- `bool authenticate(string_view user, string_view password)`;
- `uint64_t revision(string_view user, string_view name)`;
- `expected<uint32_t, io::error> uid_validity(string_view user, string_view name)`;
- `copy(user, from, uids, to, uid_validity)`, or the form without `uid_validity`, giving
  `expected<vector<stored_message>, io::error>`, `user`, `from` and `to` each a `string_view`;
- `expected<imap::quota, io::error> quota(string_view user)`.

An optional operation that takes `const string&` for a text the store only reads, and an `authenticate` that takes it
for the user or the password, do not compile: a backend made of such a store stops at a `static_assert` that names the
operation and the form it takes (its message begins `imap_backend: quota takes the user as string_view`). The operations are
called on a non-`const` object and need not be `const`; the contract asks for no `noexcept`.

## Implications

`imap_backend` implies nothing and is implied by nothing.

## Provider

None. The stores share the shape of the calls and not a body.

## Value

[imap::backend](../imap/backend/README.md): made from a `memory_backend` or a `maildir_backend` (its state bound, so
every backend of one handle is the same store), a `tracked_ptr` or a `root_ptr` to a store of the program's, a
`unique_ptr` from `make_tracked` given as a temporary, a temporary of the program's store (copied into a managed
object of its own); never from an lvalue of a plain store. It is itself a member of the family. It has the
contract's operations as members, the optional ones with `has_authenticate()`, `has_revision()`, `has_copy()`,
`has_quota()` and `has_expunge_check()`, and makes `uid_validity` and `copy` for a store without them.

## The form of a function

- A function over any store takes the value: `const imap::backend&` on a thread, `imap::backend` by value in a task or a
  field ([imap::server](../imap/server/README.md)`::backend`). Each call is one indirect call through the table, at most
  about 2 ns over the store's own method; on a `memory_backend` or a `maildir_backend` it also reaches the store through
  a handle made of its state, about 5–6 ns in all. A command does not notice either.
- A test checks membership with `static_assert(req::declares<T, net::family::imap_backend>)`, and its negation for a
  type outside the family: a class with the operations and no line, one with the line and an operation missing.

## A class of the program

A class joins by the line, `using families = sgcl::families<net::family::imap_backend>;`, and the ten operations of the
contract's shape, the optional ones where it has them; it is made with `make_tracked` and passed as a `tracked_ptr`, or
given as a temporary ([backend's constructor](../imap/backend/backend.md)). The `authenticate` a server uses takes the
user and the password as `string_view`; one taking `const string&` for either does not compile as a backend.

A store written when the contract took every text as `const string&` changes each user parameter and each name it only
reads to `string_view`: a required operation in the old form makes the class no member, a compile error where it is
bound, and an optional one in the old form stops the backend made of it at a `static_assert` naming the operation. The
texts it may keep — `create`'s name and special use, `rename`'s new name, `subscribe`'s name, `append`'s message — may
stay `const string&` or take `string_view`: the contract passes a string either way.

## Satisfied by

- [imap::memory_backend](../imap/memory_backend/README.md), [imap::maildir_backend](../imap/maildir_backend/README.md),
  [imap::backend](../imap/backend/README.md);
- a class with the line and the ten operations.

Not by a class with the operations and no line, nor by one with the line and an operation missing (an `append`), nor
by one whose `store` gives a text where a mod-sequence is due, nor by one that takes `const string&` for a user or a
name it only reads.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>
#include <sgcl/net.h>

using namespace sgcl;

// A store that lists, and has nothing else: not a store, line or no line
struct listing_only {
    using families = sgcl::families<net::family::imap_backend>;

    expected<vector<net::imap::list_entry>, io::error> mailboxes(string_view user) {
        return vector<net::imap::list_entry>();
    }
};

int main() {
    // the value: a store of the library binds its state, two backends of one store are equal
    net::imap::memory_backend mail;
    mail.add_user("ann", "secret");
    net::imap::backend a = mail;
    net::imap::backend b = mail;
    println("{} {}", a == b, a.mailboxes("ann").value().size());

    println("{} {} {}", req::declares<net::imap::memory_backend, net::family::imap_backend>,
            req::declares<net::imap::maildir_backend, net::family::imap_backend>,
            req::declares<net::imap::backend, net::family::imap_backend>);
    println("{} {}", req::declares<listing_only, net::family::imap_backend>,
            req::declares<int, net::family::imap_backend>);
}
```

Output:

```text
true 1
true true true
false false
```

## See also

- [The families of net](README.md)
- [imap::backend](../imap/backend/README.md): the value, and the rules a store keeps
- [imap::memory_backend](../imap/memory_backend/README.md), [imap::maildir_backend](../imap/maildir_backend/README.md):
  the library's stores
- [req::declares](../../core/req/declares.md)
