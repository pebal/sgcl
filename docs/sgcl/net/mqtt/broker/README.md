[sgcl](../../../README.md) › [net](../../README.md) › [mqtt](../README.md)

# sgcl::net::mqtt::broker

```cpp
#include <sgcl/net/mqtt/broker.h>   // or <sgcl/net/mqtt.h>

namespace sgcl::net::mqtt {
    class broker
    : public net::mixin::server<broker> {
    public:
        using families = sgcl::families<net::family::server>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::mqtt::broker` is an MQTT broker of both versions: clients connect over TCP ([serve](serve.md)), TLS
([serve_tls](serve_tls.md)) or a WebSocket route of an [http::server](../../http/server/README.md)
([accept](accept.md)), subscribe and publish; each message goes to the sessions whose filters match its topic, at
the lower of its QoS and the subscription's. Mosquitto's role, in a program of its own.

## Rules

- Its fields lie inline, its sessions behind one word: a copy copies the fields and shares the sessions, the retained
  messages and the connections being served. The fields are read when `serve` is called.
- **Who is served.** `authenticate` decides, CONNECT by CONNECT (a refusal is CONNACK 0x86, bad user name or
  password; 3.1.1's return code 4). A broker without it serves no one by default: every CONNECT is refused with
  CONNACK 0x87, not authorized (3.1.1's return code 5), and the connection closed, after the CONNECT's own checks and
  before a session is made, a will taken or a subscription read; over a WebSocket of [accept](accept.md) the same.
  `allow_anonymous` names the broker open to every client that reaches it (a program's own on the loopback); with
  `authenticate` set it changes nothing. `authorize` decides what a client may publish and subscribe to, never who it
  is: a broker with only `authorize` set refuses every client too, and with `authenticate` set and `authorize` empty an
  authenticated client may publish and subscribe to every topic. [publish](publish.md), the program's own, is no
  client's and is never refused for it.
- A session lives in memory for its expiry after its connection (at most `max_session_expiry`), with its subscriptions
  (at most `max_subscriptions`; a new one past it is refused in SUBACK with 0x97, 3.1.1's 0x80) and the messages
  queued for it (at most `max_queued` messages and `max_queued_bytes`, those in flight counted; past them the expired
  ones and then the oldest QoS 0 messages make room, else the new one is dropped). What was in flight when its client
  went away is sent again at its return with what is left of its expiry (one that expired meanwhile with a second: its
  delivery had begun). A client of the same id and the same user takes a session over: the old connection is told 0x8E
  and closed. A CONNECT whose user is not the session's never resumes, replaces or takes it over: it is refused with
  CONNACK 0x87, not authorized (3.1.1's return code 5), since a client id is anyone's to send; an `authenticate` that
  binds client ids to users keeps one user from holding another's id.
- A connection past `max_connections` is closed as it is accepted, before anything of it is read: its client sees the
  end of the connection, no CONNACK, and tries again as it does for a broker that is down. A CONNECT of a new session
  past `max_sessions` is refused with 0x97, quota exceeded (3.1.1's return code 3).
- Where `authenticate` is set, one user holds at most `max_sessions_per_client` sessions (a tenth of `max_sessions` by
  default) and `max_retained_per_client` retained messages (a tenth of `max_retained`), with as much of
  `max_retained_bytes` (the bytes times the share over `max_retained`: a tenth again), so that one user cannot take a
  whole store and refuse every other user's sessions or retained messages for as long as its own live. The user is the
  name as the peer sent it: every client that sends no name is one user, and an `authenticate` that lets in any name
  (or ignores it) gives a peer a fresh share for each name it sends. Without `authenticate` these two count nothing.
- One peer address holds at most `max_sessions_per_address` sessions and `max_retained_per_address` retained
  messages, with the same part of `max_retained_bytes`, the address read as for `max_connections_per_address` (an
  IPv4-mapped address as its IPv4 address), whether or not `authenticate` is set; zero, the default, holds no address
  to a share. Where both shares are set, both apply and the first one full refuses.
- Past a share a client is refused as past the store's limit: a CONNECT of a new session with 0x97, a retained message
  as below. A connection without an IP address (a Unix socket's) counts in no address's share, and
  [publish](publish.md) in no share; those are bounded by the stores' limits alone. A session counts for the user and
  the address whose CONNECT made it, offline too, until it ends (its expiry, the end of its connection when it has
  none, a clean start in its place); a client that resumes it takes nothing more. A retained message counts for the
  client that published it until another client replaces it (then that client's), it is cleared or it expires; a
  will's counts for the client of the connection that left it. Zero is no share, and a share at or past its store's
  limit leaves the limit alone.
- What an open broker leaves open: a broker with `allow_anonymous` and no `authenticate` counts no share by user, so
  one peer can take every session and every retained place, the whole of `max_sessions` and `max_retained`, until the
  program sets `authenticate` or the two options by address. Those count the peer's address, so a broker behind a load balancer or a WebSocket proxy
  sees every connection from the proxy's address and has all its clients in one share, unless it serves a listener
  of [proxy_protocol::listen](../../proxy_protocol/listen.md), whose connections carry the client's address; a client
  with many addresses has a share of each.
- A connection past `max_connections_per_address`, the connections one peer address holds at once, is closed the same
  way, as it is accepted; zero, the default, holds no address to a share. The address is the connection's remote address without its port, an
  IPv4-mapped IPv6 address taken as its IPv4 address; a WebSocket's ([accept](accept.md)) is that of its HTTP
  connection, closed once upgraded, `accept` returning `errc::quota_exceeded`; a connection without an IP address (a
  Unix socket's) counts in no address. Each connection is checked once, as it is accepted: against `max_connections`
  first, then against its address's share, so one either refuses takes no place of the other, nothing is counted for
  it and no task is made for it; one let in holds its places from then, so a connection still to send its CONNECT
  holds them. The places are counted once for the broker, its copies and every `serve` of them, as the connections of
  `max_connections` are, and a connection's places are given back when it ends, whatever ends it: a refused CONNECT, a
  refused session, the client, a timeout, [shutdown](shutdown.md), [close](close.md), or a hook of the program's that
  throws.
- A hook of the program's that throws ends that connection alone. At a CONNECT (`authenticate`, `authorize` of its
  will) the CONNECT is refused, CONNACK 0x80, unspecified error (MQTT 3.1.1 has no such code: its client reads 3,
  server unavailable), and the connection closed. At a session's PUBLISH or SUBSCRIBE (`authorize`) a client of MQTT 5
  is sent DISCONNECT 0x80, and the session ends as any end of its connection ends it: its will is sent, a session of
  no expiry removed and a persistent one kept, so such sessions never stay behind to fill `max_sessions`. Either way
  the places are given back, `on_error` is told once, with the client's address and the exception's `what()` (a
  constant text for an exception that is no `std::exception`), nothing of the exception reaches the client, and the
  broker goes on serving; nothing reaches [on_unhandled](../../../async/on_unhandled.md). What `on_error` itself
  throws is dropped.
- The share is zero by default because a broker behind a load balancer or a proxy sees every connection come from the
  proxy's address: a share there would refuse the connections past it. Through a listener of
  [proxy_protocol::listen](../../proxy_protocol/listen.md) the address is the header's source, the client the
  balancer saw; a broker that sees its clients' own addresses, directly or through such a listener, sets the share.
- What the share does not catch: an IPv6 client holds a /64 or more, so many addresses, each with a share of its own,
  and it can still take every place (lifting that takes a share per prefix, a /64 or a /24, beside the one per
  address); clients behind one NAT or proxy share one address's places, so a broker for many of them raises the share
  or sets `0`. On [serve_tls](serve_tls.md) the TLS handshake comes first: a connection past either limit is closed
  after its handshake, and the handshakes in progress count in neither: the [TLS config](../../tls/config.md)'s
  `max_handshakes` and `max_handshakes_per_address` bound them ([tls::listen](../../tls/listen.md)).
- Retained messages are kept in memory, one per topic; an empty retained message deletes it. A new one past
  `max_retained`, `max_retained_bytes` or one of its client's shares of them, after the expired ones are dropped, is
  not kept. When its sender can be
  told, it is refused and not sent either: an MQTT 5 PUBLISH of QoS 1 or 2 gets PUBACK or PUBREC 0x97, quota exceeded,
  and [publish](publish.md) returns `errc::quota_exceeded`. When it cannot (QoS 0, 3.1.1, a will), it goes to the
  subscribers there are now, as published, and is not kept. A retained message's expiry counts from its arrival: a
  subscriber gets what is left of it, and an expired one is dropped, not sent.
- A will goes out when a connection ends without DISCONNECT, after its delay unless the session comes back first.
  It is a publication: `authorize` checks its topic before the connection is taken, and a refusal is CONNACK 0x87
  (3.1.1's return code 5).
- A shared subscription (`$share/<group>/<filter>`) gets each message once per group, its members in turn, an
  online one first.
- A client past a limit is told DISCONNECT with the reason (0x81 malformed, 0x82 protocol error, 0x93 receive
  maximum exceeded, 0x95 packet too large, 0x9B QoS not supported) and closed; a PUBLISH of a client carrying a
  Subscription Identifier, which is the server's to send, is 0x82 (MQTT-3.3.4-6). One silent past one and a half
  times its keep alive is told 0x8D.
- MQTT 5's enhanced authentication (AUTH) is refused with 0x8C, bad authentication method.

## How it works

A message goes to every session it matches with the payload it came with, shared, never copied a subscriber. A
client's PUBLISH and a will keep the string their payload was received in: one string for any number of sessions,
of a string's size class (1300 bytes take 1944). [publish](publish.md) copies the program's payload and
correlation data once, into a byte buffer of their size class, before a session queue or the retained store sees
them, and every session shares that copy: one copy a publication, so what the broker keeps never holds the larger
object a piece lies in, nor changes with the program's object after the call. A message of 1 MiB queued for 64
offline sessions keeps 1129484 bytes after a full collection, against 1114364 for one session: the payload once,
and about 240 bytes for each further session.

A session keeps its client's topic aliases, up to `topic_alias_maximum` topics of up to 64 KiB each (4 MiB at the
default 64), and the messages its writer takes from the queue between two writes, in unmanaged memory the collector
counts ([collector::statistics](../../../core/collector-statistics.md)' `plain_bytes`): many sessions holding them
start its cycles as managed memory would, and a session's end gives them back.

The limits count a message by the bytes it asks for: 64, the topic, the payload, the content type, the response topic,
the correlation data, and for each user property 4, its name and its value. The blocks that hold it are larger: the
payload's block is of its size class, a string's for a received payload, a byte buffer's for a program's (at most
about 1.55 times the bytes below 32 752 bytes, twice from there to 128 KiB), and the message's own 144 bytes and its
place in the queue, about 240 bytes a session, are not counted. With one session, a client's 1300-byte payload is held
in 1944 bytes and counted as about 1364 and the topic; a program's 40000-byte payload is held in 65536 bytes and
counted as about 40064 and the topic. So what a session holds at its `max_queued_bytes` (16 MB by default), and the
retained store at `max_retained_bytes`, may be up to about twice the limit for payloads of 32 to 128 KiB and about 1.5
times it below; for small messages the uncounted 240 bytes dominate (a message of a 16-byte payload is held in about
3.6 times its count), which `max_queued` and `max_retained` bound. A payload shared by many sessions is counted in
full in each of them, so with many subscribers the count is above what is held.

An accepted connection is checked against `max_connections` and, with a share set, its address's
`max_connections_per_address` before anything of it is read or made: one past either is closed there, no task, no
read block and no count kept for it, so a client that opens connections and says nothing takes no more than its
share of the broker. The places of each address are counted in a table of the broker's, a
tree ordered by the address under the broker's lock, never hashed (the addresses come from the peers): a row per
address holding a connection, 64 bytes a row, dropped with the address's last connection, so the table keeps nothing
of a client that left and holds at most `max_connections` rows (640 000 bytes at the default 10000 connections from
as many addresses). With `max_connections` zero and a share set, the table has no bound but the connections alive;
with the share zero, the default, nothing is counted. A connection's entry and its end each cost O(log rows)
comparisons and make or free at most one row.

The shares of the sessions and the retained messages are counted in one more table of the broker's, a tree ordered
by the client's key under the broker's lock, never hashed: a row per user and a row per address that holds a session
or a retained message, with its counts, dropped when they reach zero, so it keeps nothing of a client that left and
holds at most two rows a session or a retained message, none where no share is set. A user's key is the user name as
itself up to 64 bytes and a longer one as the hex of its SHA-256, at most 67 bytes whatever the name a peer sends,
and its row costs about 140 bytes (the tree's node, 56, and the key, at most 84); an address's key is the address's
sixteen bytes, and its row about 92 bytes. So 2.3 MB at 10000 sessions of as many users and addresses, both shares
set. A CONNECT of a new session and a retained message each cost one lookup a share in
it, O(log rows), and make at most one row a share; a client's keys are made once a connection, at its CONNECT, and
only for the shares set, and the sessions and retained messages it counts for keep its rows' keys, the same
strings, never a copy.

## Member objects

| Member | Description |
|---|---|
| `authenticate` | a `function<bool(const string& client_id, const string& user, string_view password)>`: CONNECT checked; the password is the packet's, held by the broker in a [crypto::secret_text](../../../crypto/secret_text/README.md) for the call and zeroed, with the packet's bytes, once the hook answers: a hook that keeps it writes `crypto::secret_text(password)`; none by default: no client, every CONNECT refused 0x87, unless `allow_anonymous` |
| `authorize` | a `function<bool(const string& client_id, const string& user, const string& topic, bool subscribe)>`: each publication and subscription checked, 0x87 for a refusal, and a CONNECT's will as a publication to its topic; none by default: everything |
| `maximum_qos` | the most QoS taken and granted; `exactly_once` by default |
| `retain_available` | retained messages kept; `true` by default |
| `maximum_packet_size` | the largest packet taken; 1 MB by default |
| `receive_maximum` | QoS 2 publications a client may have in flight to the broker; 1024 by default |
| `topic_alias_maximum` | aliases a client may use; 64 by default |
| `max_session_expiry` | the longest a session is kept after its connection; 24 hours by default |
| `max_keep_alive` | the longest keep alive taken, told to a client that asks more; zero by default: the client's |
| `max_queued` | messages queued per session while it is offline or slow; 1000 by default |
| `max_queued_bytes` | bytes per session queued and in flight, each message by the size [How it works](#how-it-works) gives; past it the expired ones, then the oldest QoS 0 messages make room, else the new one is dropped; 16 MB by default; zero: no limit |
| `max_sessions` | the sessions kept, offline ones included; a CONNECT of a new session past it is refused, CONNACK 0x97 (3.1.1's code 3); 10000 by default; zero: no limit |
| `max_retained` | the retained messages; a new one past it is refused (PUBACK or PUBREC 0x97 under MQTT 5, `errc::quota_exceeded` from [publish](publish.md)); 10000 by default; zero: no limit |
| `max_retained_bytes` | the bytes of the retained messages, counted the same way and refused the same way; 64 MB by default; zero: no limit |
| `max_subscriptions` | subscriptions per session; a new one past it is refused in SUBACK, 0x97 (3.1.1's 0x80); 1000 by default; zero: no limit |
| `max_connections` | the connections served at once; one past them is closed as it is accepted, nothing read; 10000 by default; zero: no limit |
| `on_error` | a `function<void(const string&)>`: a hook's exception, an accept's failure; a line on stderr by default |
| `max_connections_per_address` | the connections one peer address holds at once (its remote address without the port, a WebSocket's that of its HTTP connection, an IPv4-mapped address as its IPv4 address; a Unix socket's connection counted in none), from the connection's accept; one past them is closed as it is accepted, as one past `max_connections`; zero by default: none |
| `max_retained_per_client` | the retained messages one authenticated user holds, and as much of `max_retained_bytes` (`max_retained_bytes` times it over `max_retained`); one past them is refused as one past `max_retained`; counted only where `authenticate` is set, by the user name as sent (the clients without a name one user), [publish](publish.md) in none ([Rules](#rules)); a user's row in the table of the shares about 140 bytes while it holds anything ([How it works](#how-it-works)); 1000 by default, a tenth of `max_retained`; zero: none |
| `max_sessions_per_client` | the sessions one authenticated user holds, offline ones included, each counted for the user whose CONNECT made it until it ends; a CONNECT of a new one past them is refused, CONNACK 0x97 (3.1.1's code 3); counted, and its row, as for `max_retained_per_client`, only where `authenticate` is set; 1000 by default, a tenth of `max_sessions`; zero: none |
| `max_sessions_per_address` | the sessions one peer address holds, the address as for `max_connections_per_address`, whether or not `authenticate` is set, a Unix socket's peer in none; refused as past `max_sessions_per_client`, and both apply where both are set; an address's row about 92 bytes while it holds anything; zero by default: none, so that a broker behind a proxy does not count every client as one ([Rules](#rules)) |
| `max_retained_per_address` | the retained messages one peer address holds, and as much of `max_retained_bytes` as `max_retained_per_client` takes of it; counted and refused as `max_sessions_per_address`; zero by default: none |
| `allow_anonymous` | whether a broker without `authenticate` takes anyone's CONNECT: false by default, every CONNECT then refused with CONNACK 0x87, not authorized (3.1.1's return code 5), and the connection closed, no session made, no will taken, nothing subscribed; true takes every client's, a broker open to whoever reaches it (a program's own on the loopback), `authorize` still deciding each topic where it is set. With `authenticate` set it changes nothing |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](broker.md) | a broker, or a copy that shares one |
| `(destructor)` | drops the handle |
| `operator=` | the handle of another broker |
| [serve, async_serve](serve.md) | listens on an address, or serves a listener |
| [serve_tls, async_serve_tls](serve_tls.md) | listens with TLS from the first byte |
| [accept, async_accept](accept.md) | a WebSocket connection of an http::server's request |
| [publish](publish.md) | a message to the subscribers, as from a client |
| [shutdown, async_shutdown](shutdown.md) | gracefully: every connection told and closed |
| [close](close.md) | at once: every listener and connection closed |
| [connections](connections.md) | the connections being served |

#### From net::mixin::server

[mixin::server](../../mixin/server/README.md): the forms for a thread, each the `async_` form above waited for; the
pages above say what this server does in them.

| Function | Description |
|---|---|
| [serve](../../mixin/server/serve.md) | serves an address or a listener on the calling thread |
| [serve_tls](../../mixin/server/serve_tls.md) | serves over TLS on the calling thread |
| [shutdown](../../mixin/server/shutdown.md) | ends gracefully, on the calling thread |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/mqtt.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::mqtt::broker b;
    b.allow_anonymous = true;  // every client: this program's own, on the loopback
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(b.async_serve(l));
    string url = string::concat("mqtt://", l.local_endpoint().to_string());
    b.max_queued = 100;
    net::mqtt::client a = net::mqtt::client::connect(url).value();
    net::mqtt::client c = net::mqtt::client::connect(url).value();
    c.subscribe("$share/workers/jobs/+", net::mqtt::qos::at_least_once);
    a.publish("jobs/1", "resize photo", net::mqtt::qos::at_least_once);
    println("{} {}", c.receive()->text(), b.connections());
    a.disconnect();
    c.disconnect();
    b.close();
    serving.wait();
}
```

Output:

```text
resize photo 2
```

## See also

- [family::server](../../family/server.md): the family it declares
- [client](../client/README.md)
- [mqtt](../README.md)
