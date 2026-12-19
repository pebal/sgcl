[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md)

# sgcl::net::imap::maildir_backend

```cpp
#include <sgcl/net/imap/maildir.h>   // or <sgcl/net/imap.h>

namespace sgcl::net::imap {
    class maildir_backend {
    public:
        using families = sgcl::families<net::family::imap_backend>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

Mail in Maildir directories, durable, without a database: the format of qmail, Courier and Dovecot, which other
programs read and write too. A user's INBOX is the Maildir `<root>/<user>/` (with `cur/`, `new/` and `tmp/`), a folder
`a/b` is Maildir++'s `<root>/<user>/.a.b/`, a message a file of its own. A handle of one word, its copies the same
state, safe from many threads and beside other processes using the same directories: another server, a delivery agent
writing into `new/`.

## Rules

- **Files.** A message is delivered through `tmp/` (written whole and flushed to the disk) and renamed into `cur/`, so a
  reader never sees half of it and its file needs no lock (its UID does: see below). Its flags are in its name after
  `:2,` — `D` draft, `F` flagged, `R` answered, `S` seen, `T` deleted, and keywords as the letters `a` to `z`, mapped in
  the folder's `sgcl-keywords` (at most 26 a folder: `errc::limit` past them). Its size, as IMAP sends it (CRLF line
  ends), is in its name as Dovecot's `,W=` beside Courier's `,S=` for a message the backend writes; a file from outside
  without a `,W=` that can be its size (from the file's bytes to twice them) is counted (its LF made CRLF, the file read
  in pieces) and the count kept by the handle while the file stays the same (its inode, time and size): a new handle or
  process counts again. RFC822.SIZE, STATUS SIZE and POP3's LIST so give the bytes a fetch sends, in every session.
- **What IMAP adds** is in each folder's `sgcl-uidlist`: UIDVALIDITY, the next UID, the highest mod-sequence, and per
  message its UID, mod-sequence and flags as last seen. It is rewritten whole through a temporary file and a rename,
  under an `flock` of `sgcl-uidlist.lock`, so that two processes keep it consistent. One that does not read is kept as
  `sgcl-uidlist.broken` and rebuilt, with a new UIDVALIDITY; one there that cannot be read (no access, an I/O error) is
  refused with that error, never rebuilt. Without the lock (its file cannot be opened or locked: a full disk, no
  descriptors left, a read-only folder) nothing is written: append, store, expunge, copy and rename fail with the lock's
  error, and a folder whose list would change (a new file to number) cannot be read; one as its list has it is read all
  the same. A folder's UIDVALIDITY is greater than every one the user's folders had since the user's `sgcl-uidvalidity`
  was made (an older Maildir's folders before it are not known): the last given is kept there under its own lock,
  written through to the disk, and a new one is the later of now and the last plus one, so that a folder deleted and
  made again, by any process and in the same second, never has an old one (none past 32 bits: `errc::limit`; a record
  that does not read as a number is `errc::cannot`, not the clock's guess).
- **Files from outside.** A file in `new/` (an MTA's delivery, even with LF line ends, read as CRLF) is moved into
  `cur/` and gets the next UID when the folder is next read; a file gone is an expunge; a flag changed by a rename
  gets a new mod-sequence. The server finds these on NOOP and while a session idles.
- **Names.** Folder names are modified UTF-7 on the disk, a `.` inside a name written `&AC4-`; a name whose directory
  would pass 255 bytes is `errc::cannot`. A mailbox name other than INBOX is levels parted by `/` (none empty), in
  UTF-8, at most 1024 bytes, with no control character: another one is no mailbox (`errc::nonexistent`, a revision of 0,
  an empty [path](path.md); [subscribe](subscribe.md) refuses it, `errc::cannot`). A directory whose name is not in the
  form the backend writes, decodes to a control character or is INBOX in any case, is not listed. User names are
  directories: UTF-8, not empty, at most 255 bytes, no `/`, `\`, control character or leading `.`; every method refuses
  another one (`errc::cannot`, an empty [path](path.md), a revision of 0) before a path is made of it, whatever name a
  server's login took.
- **Texts.** Every text the backend's operations and [path](path.md) take — the user, a mailbox's name, a new name, a
  special use, a message — is a [string_view](../../../core/aliases.md), which every text converts to, so a literal or a
  `std::string` is not made a `string` at the call: the backend reads it and writes it to the disk, and keeps none in
  memory. The root of the [constructor](maildir_backend.md) and the user of [add_user](add_user.md) and
  [set_quota](set_quota.md) are views too: the handle reads them and copies them into its own plain state, never keeping
  the caller's string.
- **Passwords** given to [add_user](add_user.md) are kept by the handle, each in a
  [crypto::secret_text](../../../crypto/secret_text/README.md), never written under the root, and compared through their
  digests in a time that tells nothing of them; a server's `check_password` is the way for a real service. A store that
  keeps a verifier in place of the password (an argon2 hash, SCRAM's stored keys) is planned for a later version.
  [set_quota](set_quota.md)'s limits are the handle's too.
- A copy, or a store moved from, is the same store, and [operator==](operator_cmp.md) compares that identity: two stores
  made apart differ, even two of one root. A store takes part in the atomics by its word:
  `atomic<net::imap::maildir_backend>` ([atomic](../../../core/atomic-handle/README.md)), or an
  [atomic_ref](../../../core/atomic_ref-handle/README.md) over one, loads, stores, exchanges and compares stores by
  identity.
- As an [imap::backend](../backend/README.md) — the field of a server, or a value the program keeps — the store has
  its state bound, never the handle object: every backend made of the store or of its copies is the same store
  ([==](../backend/operator_cmp.md)), the copies of the handle and the servers share its mail, and the handle may go
  first.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](maildir_backend.md) | the users' Maildirs under a root |
| `(destructor)` | drops the handle |
| `operator=` | the handle of another store |
| [add_user](add_user.md) | a user's Maildir made, a password kept |
| [path](path.md) | the directory of a mailbox |
| [set_quota](set_quota.md) | limits of a user's storage and messages |

#### The backend's

| Function | Description |
|---|---|
| [append](append.md) | a message delivered |
| [authenticate](authenticate.md) | whether a password is a user's |
| [copy](copy.md) | messages copied by hard links |
| [create](create.md) | a folder made |
| [expunge](expunge.md) | messages removed |
| [mailboxes](mailboxes.md) | a user's folders |
| [open](open.md) | a folder read: UIDs, flags, mod-sequences, dates, sizes |
| [quota](quota.md) | a user's usage and limits |
| [read](read.md) | a message's bytes |
| [remove](remove.md) | a folder removed |
| [rename](rename.md) | a folder renamed |
| [revision](revision.md) | a number that moves with every change of the files |
| [store](store.md) | new flags kept, by renames |
| [subscribe](subscribe.md) | a subscription made or removed |
| [uid_validity](uid_validity.md) | a folder's UIDVALIDITY |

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
    net::imap::maildir_backend mail("mail");  // a directory of the program's
    mail.add_user("alice", "secret");
    mail.append("alice", "INBOX", "Subject: kept\r\n\r\non disk\r\n", {net::imap::flag::seen});
    mail.create("alice", "Archive/2026", "");
    auto boxes = mail.mailboxes("alice");
    for (const net::imap::list_entry& e : *boxes) {
        println("{} in {}", e.name, mail.path("alice", e.name));
    }
    println("{}", *mail.read("alice", "INBOX", 1));
}
```

Output:

```text
INBOX in mail/alice
Archive/2026 in mail/alice/.Archive.2026
Subject: kept

on disk

```

An [SMTP server](../../smtp/server/README.md) delivering into it, the mail an IMAP server of the same root then
serves (the append writes and flushes the file on the handler's worker):

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/imap.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::imap::maildir_backend mail("mail");
    mail.add_user("bob");
    net::smtp::server mx;
    mx.handle([mail](net::smtp::message m) {
        mail.append("bob", "INBOX", string(m.bytes()));
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(mx.async_serve(l));
    string url = string::concat("smtp://", l.local_endpoint().to_string());
    net::smtp::send(url, encoding::email("alice@example.com", {"bob@example.org"}, "Hello",
                                         "Hi, Bob."));
    mx.close();
    serving.wait();
    auto inbox = mail.open("bob", "INBOX");
    auto text = mail.read("bob", "INBOX", inbox->messages[0].uid);
    println("{} | {}", inbox->messages.size(), encoding::email::parse(*text)->subject());
}
```

Output:

```text
1 | Hello
```

## See also

- [backend](../backend/README.md), [memory_backend](../memory_backend/README.md)
- [server](../server/README.md), [smtp::server](../../smtp/server/README.md)
- `tests/net/imap/maildir.cpp` (the files, what other programs do to them, two handles on one directory)
- [family::imap_backend](../../family/imap_backend.md): the family of the stores of mail, and what a store of the
  program's has
