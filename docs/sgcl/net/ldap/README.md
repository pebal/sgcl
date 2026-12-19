[sgcl](../../README.md) › [net](../README.md) › ldap

# sgcl::net::ldap

```cpp
#include <sgcl/net/ldap.h>   // namespace sgcl::net::ldap
```

An LDAP client (RFC 4511): what Go leaves to `go-ldap` and Python to `ldap3`. A [client](client/README.md)
connects over TCP, TLS from the first byte (`ldaps://`) or StartTLS, binds — simple, SASL PLAIN or EXTERNAL —
and then searches, adds, modifies, renames, compares and removes entries, or sends an extended operation such as
[who_am_i](client/who_am_i.md). A filter is written as RFC 4515 writes it, `(&(objectClass=person)(mail=*@example.com))`,
and read into BER before anything is sent; the entries come back as plain values of strings.

The messages are BER read and written by [encoding::asn1](../../encoding/asn1/README.md). Several operations may be
in flight on one connection at once, from several tasks, but a bind goes alone (rule 5); each waits for the messages
of its own id. Paged results (RFC 2696) are asked for by a page size and read to the last page, or to the search's
`max_entries`; a referral is reported, never followed.

## The rules

1. A URL names the server: `ldap://host[:389]`, `ldaps://host[:636]` (TLS from the first byte), the scheme in any
   case, or `host[:port]`; a user and password in it are a simple bind's DN and password, made at
   [connect](client/connect.md). Another scheme is `net::errc::unsupported_scheme`, and a host with a control byte or
   a separator `net::errc::invalid_address`, both before anything is dialed. An error quotes the URL without its user
   and password.
2. Passwords are not sent in clear text by surprise: `security::automatic` takes StartTLS on `ldap://` and fails
   when the server refuses it; `security::none` is for a loopback or a unix socket.
3. A refusal is an error of the category `"ldap"` whose value is the result code of RFC 4511 ([errc](errc.md));
   [result_of](result_of.md) gives the whole result back: the code, the matched DN, the server's message and the
   referrals. A server's code past 999 is read as 80, other: the client's own codes begin at 1000.
4. Every call that waits has two forms, `search()` on a thread and `co_await async_search()` in a task.
5. Each operation waits at most the options' timeout for its answer; past it the operation is abandoned
   (AbandonRequest) and its error is `ETIMEDOUT`, the session goes on. A [bind](client/bind.md) and
   [StartTLS](client/start_tls.md) are the exceptions: RFC 4511 lets neither be abandoned (§4.11) nor any message
   follow its request before its response (§4.2.1, §4.14.1), so past the timeout they send nothing and end the
   session, every later call answering the same error; a program that wants to go on connects again. The client
   keeps that order around a bind by holding calls back: a bind waits until the operations in flight have their
   answers or their timeouts and is then the next request sent, and a call started from a bind's call to its
   response waits for that response before anything of it is sent. StartTLS is refused meanwhile, and an
   [unbind](client/unbind.md) is the session's last request: it waits for the response of a bind that has been sent,
   never for one still waiting for its turn, and the calls held then answer `io::errc::closed` unsent. A held call's
   timeout counts from the call: past it an operation answers `ETIMEDOUT` with nothing sent and the session goes on,
   a bind ends the session. Where an operation reaches its timeout while a bind waits, its AbandonRequest follows
   the bind's response if the bind has been sent or is next; while the bind still waits for another operation, the
   AbandonRequest goes at once and the bind follows it. The pages of a paged search are requests of their own, so a
   bind may come between two of them ([search](client/search.md)).
6. A [client](client/README.md) is a handle of one word: a copy is the same session. An empty one
   (default-constructed) throws `std::logic_error` from every operation but `operator bool` and `==`. The structures
   hold strings.
7. A server never decides how much of the client's memory an operation takes. A search keeps at most 100 000 entries
   and 256 MiB of their messages by default ([search_request](search_request.md)'s `max_entries` and `max_bytes`):
   past either the result is truncated. An [extended](client/extended.md) operation counts its intermediate
   responses without keeping them: past 100 000 of them or 256 MiB of their messages it answers
   `errc::limit_exceeded` at once and abandons the operation, the session going on; StartTLS, which cannot be
   abandoned, ends the session instead (rule 5). An operation answered by one message (bind, add, modify, remove,
   rename, compare) to which a server sends an entry, a reference or an intermediate response ends the session with
   `errc::malformed`, nothing of it kept.

## Functions

| Function | Header | Description |
|---|---|---|
| [category](category.md) | `error.h` | the error category of `errc`, named `"ldap"` |
| [dn_escape](dn_escape.md) | `client.h` | a value escaped for a DN's attribute value |
| [filter_escape](filter_escape.md) | `client.h` | a value escaped for a filter's text |
| [make_error_code](make_error_code.md) | `error.h` | an `errc` as an `error_code` |
| [result_of](result_of.md) | `error.h` | the server's result an error carries |

## Classes

| Class | Header | Description |
|---|---|---|
| [attribute](attribute.md) | `types.h` | an attribute of an entry: its name and values |
| [client](client/README.md) | `client.h` | a session with an LDAP server: bind, search, add, modify, rename, compare, remove |
| [client::options](client-options.md) | `client.h` | the security, TLS, the timeout, the stop |
| [entry](entry/README.md) | `types.h` | an entry: its DN and its attributes |
| [modification](modification.md) | `types.h` | one change of a modify |
| [result](result.md) | `error.h` | a server's result: the code, the matched DN, the message, the referrals |
| [search_request](search_request.md) | `types.h` | what a search asks: base, scope, filter, attributes, limits, paging |
| [search_result](search_result.md) | `types.h` | what a search gives: the entries and the references |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [deref](deref.md) | `types.h` | when aliases are followed |
| [errc](errc.md) | `error.h` | the result codes of LDAP and the client's own failures |
| [modify_op](modify_op.md) | `types.h` | how a modification changes an attribute |
| [scope](scope.md) | `types.h` | how far a search looks under its base |
| [security](security.md) | `types.h` | TLS from the first byte, StartTLS, or none |

## See also

- [encoding::asn1](../../encoding/asn1/README.md): the BER of the messages
- [tls](../tls/README.md)
- [Benchmarks](../benchmarks.md)
- RFC 4511, RFC 4513, RFC 4515, RFC 2696, RFC 4532; `tests/net/ldap/` (OpenLDAP's slapd and its command line
  clients against the client and the test server)
