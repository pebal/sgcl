[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md)

# sgcl::net::imap::server

```cpp
#include <sgcl/net/imap/server.h>   // or <sgcl/net/imap.h>

namespace sgcl::net::imap {
    class server
    : public net::mixin::server<server> {
    public:
        using families = sgcl::families<net::family::server>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::imap::server` is an IMAP server (RFC 9051, IMAP4rev2, with IMAP4rev1's clients) over a
[backend](../backend/README.md) that keeps the mail: the protocol and its extensions are the server's, the users,
mailboxes, messages, UIDs, flags and mod-sequences the backend's. Sessions run as tasks, one per connection. A mailbox
open in any session has a hub in the server that holds its messages' data while it is open, makes every change through
the backend and tells the other sessions that have it selected: each announces it at its next command (EXISTS, EXPUNGE
or VANISHED, FETCH of flags) in its own numbering, at once while it idles. A delivery made through the backend by the
program (a memory_backend's or a maildir_backend's `append`, from an SMTP server's handler) wakes an idling session at
once; a change made to Maildir directories by another process is found by the idling sessions' poll and by every NOOP.
The hub is read from the backend outside the server's lock: what the sessions append meanwhile is taken in, and a
DELETE, RENAME or CREATE of the mailbox meanwhile has it read again; a SELECT whose read is overtaken so three times in
a row, or that comes while such a command of it runs, answers NO [UNAVAILABLE].

A server holds its connections and open mailboxes by one word, which its copies share. The settings are public fields
beside it (760 bytes in all, the [backend](../backend/README.md) three words of them), each copy's own, read when
serve() is called, as [http::server](../../http/server/README.md)'s are. With its fields beside the word, a server is
no one-word handle: it takes no part in the atomics, and has no `==`.

## Rules

- **Capabilities.** IMAP4rev1 IMAP4rev2 LITERAL+ SASL-IR ENABLE IDLE NAMESPACE UIDPLUS UNSELECT MOVE CONDSTORE QRESYNC
  ESEARCH SEARCHRES SPECIAL-USE CREATE-SPECIAL-USE LIST-EXTENDED LIST-STATUS CHILDREN ID UTF8=ACCEPT SORT
  SORT=DISPLAY THREAD=ORDEREDSUBJECT THREAD=REFERENCES WITHIN BINARY STATUS=SIZE MULTIAPPEND APPENDLIMIT; QUOTA when the
  backend has quotas, COMPRESS=DEFLATE after the login, STARTTLS with a `tls`, AUTH=PLAIN and LOGIN, and XOAUTH2 and
  OAUTHBEARER with a `check_token`.
- **Logins.** `check_password` decides LOGIN, AUTHENTICATE PLAIN and LOGIN; without it the backend's `authenticate` does
  (a [memory_backend](../memory_backend/README.md)'s users), and a backend without one refuses every login.
  `check_token` decides XOAUTH2 and OAUTHBEARER. The password and the token reach the hook as `string_view`, the bytes
  the client sent, read for the call and not kept: a LOGIN's password lies in the command's buffer, which the server
  zeroes once the command is answered, the hook or the backend asked or the command refused before them (malformed,
  before STARTTLS, once logged in), and when the session ends with a command never run (a line past `max_command_bytes`,
  the connection ended inside it), and an AUTHENTICATE answer is decoded into a buffer that zeroes its bytes when the
  exchange ends, its base64 zeroed once decoded or refused. The connection's read block is zeroed where it held such a
  line once the line is answered or refused (the commands buffered behind it stay), at STARTTLS and when the session
  ends; a LOGIN or AUTHENTICATE line refused before it is read whole (a synchronizing literal past the cap,
  `BAD [TOOBIG] Literal too big`, or a malformed continuation, `BAD Invalid command`) is zeroed in the block and in the
  command's buffer before its answer, as an answered one is, and a line read in pieces grows in storage that zeroes what
  it leaves behind. SCRAM's client-final message, which carries the proof, is read in the line's zeroing buffer.
  An AUTHENTICATE line's base64, the initial response and each answer, is read strictly, as RFC 9051's grammar writes
  it (`base64 = *(4base64-char) [base64-terminal]`) and the smtp and pop3 servers read it: a text without its padding,
  anything after the padding, bits past the data in the last character or another character outside the alphabet is
  refused, `BAD Invalid initial response` or `BAD Invalid base64`, and the exchange ends. The initial response ends
  where the command's grammar ends it, at a space or at a byte outside the printable ASCII range; what follows, when
  the part before it decodes, is answered `BAD Invalid AUTHENTICATE arguments`. `=` alone is the empty response, in the initial response and in an
  answer. The base64 is decoded by sums of masks in constant time, so the time and the cache lines of a credential's
  decoding depend on its length and layout alone, never on its characters. A
  program that keeps the password copies it into a [crypto::secret_text](../../../crypto/secret_text/README.md). A
  lambda written `(const string&, const string&)` does not compile, since a `string` is made of a view only explicitly;
  it would make a managed copy of the password for each call, which nobody zeroes: the hook is written
  `(const string& user, string_view password)`. After `max_auth_failures` failures the connection is told BYE. With a
  `tls`, LOGIN and AUTHENTICATE are refused before STARTTLS (LOGINDISABLED, PRIVACYREQUIRED), and what a client sent in
  the clear behind STARTTLS is dropped, never read as the first bytes of the protected stream.
- **Limits.** A command line past `max_command_bytes` ends the connection with BYE [TOOBIG]. A literal is at most
  `max_literal_bytes` once logged in and at most `max_command_bytes` before the login (a client nobody knows yet sends
  no 64 MiB, RFC 7888); one past its limit is refused with BAD [TOOBIG] before the client sends it (a synchronizing
  one), or ends the connection (one of LITERAL+, which the client sent anyway). A whole command, its lines and literals
  together, is at most `max_command_bytes` past its literal limit: a command of lines that each end in an empty literal
  ends the connection with BYE [TOOBIG] there. A connection silent for `idle_timeout` (30 minutes, RFC 9051 §5.4) is
  closed, `login_timeout` before the login. A LIST of more than 100 patterns is BAD [LIMIT]; a STORE, or a message of
  an APPEND, that names more than 128 keywords (one in two cases counted once) is NO [LIMIT] before anything is stored
  or appended.
- **Connections.** A connection past `max_connections` (1000 by default, zero none) is told
  `* BYE [UNAVAILABLE] Too many connections` and closed before its session is made; so is a connection past
  `max_connections_per_address` (100 by default), the connections one peer address holds at once; zero holds no
  address to a share. The address is the connection's remote address without its port, an IPv4-mapped IPv6 address
  taken as its IPv4 address (a client counts once whether it reaches a dual-stack listener or an IPv4 one); a
  connection without an IP address (a Unix socket's) counts in no address. Each connection is checked once, as it is
  accepted: against `max_connections` first, then against its address's share, so one the server's limit refuses takes
  no place of its address. The places are counted once for the server, its copies and every `serve` of them, as the
  connections of `max_connections` are, and a connection's place is given back when its session ends, after the
  connection is closed, whatever ends it (LOGOUT, an error, a timeout, an exception, [shutdown](shutdown.md),
  [close](close.md)). What the share does not catch: an IPv6 client holds a /64 or more, so many addresses, each with a
  share of its own, and it can still take every slot (lifting that takes a share per prefix, a /64 or a /24, beside the
  one per address); clients behind one NAT or proxy share one address's places, so a server for many of them raises
  the share or sets zero. On [serve_tls](serve_tls.md) the TLS handshake comes first: a connection past either limit
  is refused after its handshake, and the handshakes in progress count in neither: the
  [TLS config](../../tls/config.md)'s `max_handshakes` and `max_handshakes_per_address` bound them
  ([tls::listen](../../tls/listen.md)).
- **Names.** A mailbox name with a control character (a line feed a literal carries) is refused, NO [CANNOT]. LIST
  matches its patterns in time proportional to the pattern and the name, whatever its wildcards, each pattern once
  however often it is given, and finds a name and the parents it implies in constant time.
- **Appends.** APPEND of several messages (MULTIAPPEND, RFC 3502) is all or nothing: when one of them is refused (a
  quota, a backend's failure, its append throwing), those appended before it are expunged again and no session is told of them (a session
  that saw them meanwhile through its hub is told they are gone). An APPEND, a COPY or a MOVE whose target is deleted,
  renamed or made again through the server while it runs is answered OK without APPENDUID or COPYUID (a COPY into a
  selected mailbox deleted or renamed meanwhile too): each message went into the mailbox the name had when it was
  written, and the sessions with the name open read the mailbox it has now; a MULTIAPPEND overtaken half-way stops, NO
  [UNAVAILABLE] (or the refusal of the message that failed), the messages written before staying where they went. While
  a DELETE or RENAME of a mailbox runs, a SELECT of it, and the STORE, EXPUNGE, COPY and MOVE of a session that has it
  selected, answer NO [UNAVAILABLE] (a CLOSE closes it without expunging, a FETCH leaves \Seen unset); once it is done,
  a session that had it selected answers a command on it (CLOSE, EXPUNGE, FETCH, STORE, COPY, SEARCH and the like) with
  BYE [NONEXISTENT] and runs nothing, and its NOOP, CHECK or IDLE says BYE beside their answer. A STORE, a COPY and a
  MOVE (of their source) and an expunge the server makes (EXPUNGE, CLOSE, MOVE, a MULTIAPPEND undone) name the
  UIDVALIDITY their UIDs are of, so that a backend that checks it leaves a mailbox made again by another program alone:
  the session then says BYE, nothing stored, copied or taken, and a MOVE gives no COPYUID. A MULTIAPPEND undone takes
  each message back from the mailbox it went into (the UIDVALIDITY a backend's append gives), so the messages that went
  into a mailbox made again since stay where they went, gone with it or renamed, and the refusal is answered NO. One
  whose mailbox was deleted or renamed and made again by another program between its appends, its messages in two
  mailboxes, stops as one overtaken by the server's own change does: those the mailbox the name has now got are taken
  out again, the others stay where they went, NO [UNAVAILABLE] without APPENDUID (no one UIDVALIDITY names where its
  messages went, RFC 4315); so does a COPY or a MOVE whose copies went into two (a backend without a copy of its own,
  read and appended), a MOVE taking nothing from its source. With a backend whose expunge checks no UIDVALIDITY, only
  the messages in the mailbox of the UIDVALIDITY the name has when the server reads it are taken out. APPENDUID and
  COPYUID name the UIDVALIDITY the backend gave for the mailbox written into. A backend that checks no UIDVALIDITY
  changes, copies and expunges by the name.
- **Exceptions.** A backend that throws in a command makes that command's answer NO [SERVERBUG], and the session
  goes on. A change it throws in is taken as refused: a MULTIAPPEND takes back the messages appended before (as
  above), and after a STORE, an EXPUNGE, a COPY or a MOVE that throws the mailbox is read again (of a COPY and a
  MOVE, the target; a MOVE takes nothing from its source), so that every session sees what the backend did change.
  A backend's read that throws after a change was made in full (its revision) leaves the change made, though the
  answer is NO [SERVERBUG]. An exception in the poll of an IDLE, or one that is not a `std::exception`, ends that
  session alone: BYE [SERVERBUG], and the connection is closed. Each is reported to `on_error`; what `on_error`
  itself throws is dropped, so it never ends a session or skips its end.
- **A DELETE that left something behind.** A backend's own failure of a DELETE (not one of imap's `errc`) for a
  mailbox in the backend's list before the call and no longer in it after took effect: the answer is OK, a session
  that had it selected ends with BYE [NONEXISTENT], and the failure (a maildir file that could not be deleted) goes to
  `on_error`, never to the client; an `ENOENT` (another session took the mailbox first) left nothing over and is not
  reported. A name that was no mailbox is NO with the backend's error, as RFC 9051 has it.
- **Threads.** THREAD=REFERENCES follows References of any depth (the mail of anyone who sends some) without a
  recursion, in O(n log n) for n ids and messages: every message matched is in the answer.
- **Searches** are the server's, over the backend's messages: flags, numbers, sizes and dates at once, the header and
  the text read for a key that needs them, the encoded words of a header decoded, a body's transfer encoding and
  charset undone, strings matched without regard to case by Unicode's full case folding. SORT and THREAD keep what
  they read of a message while the mailbox is open; so do ENVELOPE and BODYSTRUCTURE.
- **Pipelining.** Commands that come pipelined are answered in one write while the next is already buffered whole.
- **Shutdown.** [shutdown](shutdown.md) closes the listeners, tells the sessions waiting for a command BYE and closes
  them, lets each other end after its command, and returns when all have; [close](close.md) closes everything at once.

## How it works

A session reads a command whole, its literals inline, into a buffer of its own, and builds its replies in another,
written once the commands that came together are answered. A literal grows the command buffer as its bytes arrive
(doubling from the read's block), never to its announced size before them. Between commands a session keeps at most
64 KiB of command buffer and 1 MiB of reply buffer: the room a large APPEND or FETCH grew them to is given back when
the next command begins (the reply buffer when its bytes are written), so that an idle session holds about what a
short command needs, whatever its largest message was. The check is one compare a command; only a command past
64 KiB pays the allocator again. When the session ends, however it ends, the command buffer and the read block are
zeroed and given back with the reply buffer, at once: a session whose client went away in the middle of a command or
a literal leaves nothing of it for the collector's sweep. A selected mailbox costs the session 4 bytes a message for
its numbering and 4 for each message recent in it; each list of changes waiting to be told (new, expunged, changed
messages) is trimmed once it passes twice the messages of the mailbox and of the numbering together, and its room
grows by doubling, so a list holds up to about 16 bytes for each of those. All of it is given back when the session
leaves the mailbox: CLOSE, UNSELECT, another SELECT, its own RENAME or DELETE of the mailbox, the session's end; a
mailbox another session deletes or renames ends this one at its next command (BYE), which gives them back. The buffers, the read block and these lists are unmanaged memory that the collector
counts ([collector::statistics](../../../core/collector-statistics.md)' `plain_bytes`): many live sessions over
large mailboxes start its cycles as managed memory would. A FETCH's items (a section's list of header fields
among them, within `max_command_bytes`) and the messages it names, 8 bytes a message, are counted the same way while
its answers are written, and given back when the FETCH ends.

A sequence set a client sends is never expanded into its numbers. A command's set is sorted and joined once, and
each message of the mailbox is then a search among its ranges; the UIDs gone that a SELECT with QRESYNC or a UID
FETCH with VANISHED reports are written as ranges, from the joined set and the gaps between the mailbox's messages.
The work and the memory follow the messages and the ranges sent, never the span of UIDs a few bytes name
(`1:4294967295`, or `1:*` repeated through a whole command).

An accepted connection is checked against `max_connections` and its address's `max_connections_per_address` before
its session is made: one past either is told BYE and closed there. The places of each address are counted in a table
of the server's, a tree ordered by the address under the server's lock, never hashed (the addresses come from the
peers): a row per address with a session at work, 64 bytes a row, dropped with the address's last session, so the
table keeps nothing of a client that left and holds at most `max_connections` rows (64 KB at the default 1000
connections from as many addresses). With `max_connections` zero and a share set, the table has no bound but the
connections alive; with the share zero nothing is counted. A connection's entry and its end each cost O(log rows)
comparisons and make or free at most one row.

## Member objects

| Member | Description |
|---|---|
| `imap::backend backend` | where the mail is ([backend](../backend/README.md)): the library's store or a store of the program's, held as the value; a memory_backend of the server's own by default; an empty one (made of a null pointer) is refused by [serve](serve.md) and [serve_tls](serve_tls.md) with `std::invalid_argument` |
| `function<bool(const string&, string_view)> check_password` | the user and the password of LOGIN and AUTHENTICATE PLAIN or LOGIN, the password a view read for the call (the Logins rule): whether they log in; empty, the default, the backend's `authenticate` |
| `function<bool(const string&, string_view)> check_token` | the user and the bearer token of XOAUTH2 and OAUTHBEARER (RFC 7628), the token a view as above; empty, the default: neither offered |
| `function<optional<sasl::scram_credentials>(const string&, sasl::scram_hash)> scram_credentials` | the stored keys of a user for AUTHENTICATE SCRAM-SHA-256 and SCRAM-SHA-1 ([sasl](../../sasl/README.md); their -PLUS over TLS, bound to the channel), nullopt for a user without them; empty, the default: SCRAM not offered |
| `optional<net::tls::config> tls` | STARTTLS offered with this [config](../../tls/config.md), the logins refused before it; none by default |
| `duration idle_timeout` | an authenticated connection silent this long is closed; 30 minutes by default (RFC 9051 §5.4: at least 30) |
| `duration login_timeout` | the same before the login; 60 s by default |
| `duration poll_interval` | how often an idling session asks the backend for changes made outside the server; 10 s by default, zero never |
| `size_t max_literal_bytes` | the largest literal once logged in, the largest message appended (APPENDLIMIT), and the literals of one command together; 64 MiB by default; before the login a literal is at most `max_command_bytes` |
| `size_t max_command_bytes` | the longest command line; a whole command, its lines and literals together, is at most this past its literal limit; 64 KiB by default |
| `size_t max_connections` | past it a connection is told BYE; 1000 by default, zero none |
| `int max_auth_failures` | failed logins before the connection is closed; 3 by default, zero none |
| `bool compress` | COMPRESS=DEFLATE (RFC 4978) offered; `true` by default |
| `vector<pair<string, string>> id` | the server's answer to ID (RFC 2971); `{{"name", "sgcl"}}` by default |
| `string greeting` | the text of the greeting; `"IMAP4rev2 server ready"` by default |
| `function<void(const string&)> on_error` | a backend's failure or exception (a command's, an IDLE's poll), a session ended by an exception, an accept's failure; a line on stderr by default |
| `size_t max_connections_per_address` | the connections of one peer address at once (its remote address without the port, an IPv4-mapped address as its IPv4 address; a Unix socket's connection counted in none), past it a connection is told BYE; 100 by default, zero none |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](server.md) | constructs a server over a memory_backend of its own |
| `(destructor)` | drops the handle; the server goes on while a copy or a serve() holds it |
| `operator=` | the handle of another server, the settings copied |
| [serve, async_serve](serve.md) | listens on an address, or takes a listener's connections, and serves |
| [serve_tls, async_serve_tls](serve_tls.md) | listens over TLS from the first byte (port 993) and serves |
| [shutdown, async_shutdown](shutdown.md) | ends gracefully |
| [close](close.md) | ends at once |
| [connections](connections.md) | the number of connections being served |

#### From net::mixin::server

[mixin::server](../../mixin/server/README.md): the forms for a thread, each the `async_` form above waited for; the
pages above say what this server does in them.

| Function | Description |
|---|---|
| [serve](../../mixin/server/serve.md) | serves an address or a listener on the calling thread |
| [serve_tls](../../mixin/server/serve_tls.md) | serves over TLS on the calling thread |
| [shutdown](../../mixin/server/shutdown.md) | ends gracefully, on the calling thread |

## Example

A server of a user's mail in memory, and a client of the same program reading it:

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
    auto s = session.status("INBOX");
    println("{} message, {} unseen", s->messages, s->unseen);
    srv.close();
}
```

Output:

```text
1 message, 1 unseen
```

A Maildir server on port 993, TLS from the first byte, the users' passwords checked by the program:

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/imap.h>
#include <sgcl/net/tls.h>

using namespace sgcl;

int main() {
    net::imap::server srv;
    srv.backend = net::imap::maildir_backend("/var/mail");
    srv.check_password = [](const string& user, string_view password) {
        return user == "alice" && password == "secret";
    };
    net::tls::config tls;
    tls.identities = {net::tls::identity(io::read_text("/etc/ssl/mail.pem"),
                                         crypto::read_secret("/etc/ssl/mail.key"))};
    auto r = srv.serve_tls(":993", tls);
    println("{}", r.error().message());
}
```

## See also

- [family::server](../../family/server.md): the family it declares
- [backend](../backend/README.md), [memory_backend](../memory_backend/README.md), [maildir_backend](../maildir_backend/README.md)
- [client](../client/README.md): the other side
- [http::server](../../http/server/README.md): the same model of fields and serve()
- `tests/net/imap/server.cpp` (raw sessions: every command, literals, limits, STARTTLS, two sessions),
  `tests/net/imap/interop.cpp` (Python's imaplib and curl as clients)
