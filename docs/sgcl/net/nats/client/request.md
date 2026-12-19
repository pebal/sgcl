[sgcl](../../../README.md) › [net](../../README.md) › [nats](../README.md) › [client](README.md)

# sgcl::net::nats::client::request, async_request

```cpp
expected<message, io::error> request(const string& subject,                                                            // (1)
                                     const req::declares<sgcl::family::bytes> auto& data,
                                     duration timeout = std::chrono::seconds(2)) const;
async::task<expected<message, io::error>> async_request(const string& subject,                                         // (2)
                                                        const req::declares<sgcl::family::bytes> auto& data,
                                                        duration timeout = std::chrono::seconds(2)) const;
template<class B, class E> requires req::declares<B, sgcl::family::bytes>
expected<message, io::error> request(const string& subject, const expected<B, E>& data,                                // (3)
                                     duration timeout = std::chrono::seconds(2)) const;
template<class B, class E> requires req::declares<B, sgcl::family::bytes>
async::task<expected<message, io::error>> async_request(const string& subject,                                         // (4)
                                                        const expected<B, E>& data,
                                                        duration timeout = std::chrono::seconds(2)) const;
expected<message, io::error> request(const string& subject, span<const byte> data,                                     // (5)
                                     duration timeout = std::chrono::seconds(2)) const;
async::task<expected<message, io::error>> async_request(const string& subject,                                         // (6)
                                                        span<const byte> data,
                                                        duration timeout = std::chrono::seconds(2)) const;
expected<message, io::error> request(const string& subject, string_view data,                                          // (7)
                                     duration timeout = std::chrono::seconds(2)) const;
async::task<expected<message, io::error>> async_request(const string& subject, string_view data,                       // (8)
                                                        duration timeout = std::chrono::seconds(2)) const;
expected<message, io::error> request(const string& subject, std::nullptr_t,                                            // (9)
                                     duration timeout = std::chrono::seconds(2)) const = delete;
async::task<expected<message, io::error>> async_request(const string& subject, std::nullptr_t,                         // (10)
                                                        duration timeout = std::chrono::seconds(2)) const = delete;
expected<message, io::error> request(const message& m,                                                                 // (11)
                                     duration timeout = std::chrono::seconds(2)) const;
async::task<expected<message, io::error>> async_request(const message& m,                                              // (12)
                                                        duration timeout = std::chrono::seconds(2)) const;
```

A request and its first reply: the message published with a reply subject under this client's inbox (one
subscription for every request of the connection), the reply waited for. A server of headers tells at once when
no one subscribes to the subject. The data is bytes, as [publish](publish.md) takes them:

- (1–2) An object of the [bytes](../../../core/family/bytes.md) family: a `string`, a `string_slice`, a
  `vector<byte>`, a `dynamic_array<byte>`, a `slice<const byte>`, a class of the program that declares it.
- (3–4) An [expected](../../../core/expected/README.md) of such an object, passed whole
  (`request("s", io::read_file(p))`), taken as its value: kept as the object of (1–2) is, with no `*` at the call;
  without a value, `bad_expected_access<E>` with the error's message, at the call.
- (5–6) Bytes without an owner, a [span](../../../core/aliases.md): a `std::vector<std::byte>`, a `std::array`, a
  buffer on the stack, a `slice<byte>`.
- (7–8) Text without an owner, a [string_view](../../../core/aliases.md): a literal, a `char` array (read to its
  NUL), a `const char*`, a `std::string`, a `std::string_view`.
- (9–10) `nullptr`, `0` and `NULL` do not compile: no data is `""`.
- (11–12) A whole message: its headers.

## How it works

Every form makes the request's message at the call, `request` too, since a request lives on after its write until
its reply comes; the asynchronous forms make it before their task, so their arguments may be temporaries:

- an object of the family is kept with its owner, no copy, for as long as the request lasts (a piece keeps its whole
  owner alive that long, a `vector<byte>` is shared, not a snapshot); a member without an `as_slice()` of its own is
  copied once, as a span is;
- a span or a text is copied once, into a byte buffer of its size class: at most about 1.55 times the bytes below
  32 752 bytes (1000 bytes take 1024, 1400 take 2048), at most twice from there to 128 KiB (40000 take 64 KiB), the
  bytes and one 64 KiB granule above (1 MiB takes 1088 KiB).

The reply's data is a string of its own: its [text](../message/text.md) is that string, no copy. The timeout counts
from the request's write; one task of the client watches the deadlines of all its requests, so a request makes no
timer of its own ([client](README.md#how-it-works)); past its deadline the request is taken off the client and its
late reply dropped.

## Parameters

| Parameter | Description |
|---|---|
| `subject` | the subject of the service |
| `data` | the request's bytes |
| `m` | a whole message: its headers |
| `timeout` | how long the reply is waited for; zero: no limit |

## Return value

The reply; `errc::no_responders` when no one subscribes to the subject, `ETIMEDOUT` past the timeout, the
connection's end. Checked as [publish](publish.md) checks a message, before the request is registered and anything
sent: `errc::invalid_subject` for a subject with a wildcard or white space, `errc::max_payload` past the server's
limit (the header block and the data together), `errc::malformed` for a header with CR, LF or a ':' in its name,
`errc::server_error` for headers to a server that takes none.

## Complexity

A round trip through the responder.

## Exceptions

- (1–8), (11–12) `std::logic_error` when the handle is empty (default-constructed); (2), (4), (6), (8) and (12)
  throw it at the call, before a task is made.
- (1), (3), (5), (7), (11) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be
  started.
- (1–2) What the object's `as_slice()` throws (its `as_span()` for one without); the library's members throw
  nothing.
- (3–4) What (1–2) throw; `bad_expected_access<E>` with the error's message when `data` holds no value, at the
  call, before a task is made.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/nats.h>

using namespace sgcl;

int main() {
    net::nats::client nc = net::nats::client::connect("nats://localhost:4222").value();
    net::nats::subscription service = nc.subscribe("time.utc").value();
    auto responder = async::spawn(
        [](net::nats::client nc, net::nats::subscription service) -> async::task<> {
            auto m = co_await service.async_receive();
            co_await nc.async_respond(*m, "12:00");
        }(nc, service));
    println("{}", nc.request("time.utc", "now?").value().text());
    responder.wait();
    auto none = nc.request("nobody.home", "x");
    println("{}", none.error().code() == net::nats::errc::no_responders);
}
```

Output:

```text
12:00
true
```

## See also

- [respond](respond.md)
- [client](README.md)
