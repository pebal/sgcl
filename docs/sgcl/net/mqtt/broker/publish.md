[sgcl](../../../README.md) › [net](../../README.md) › [mqtt](../README.md) › [broker](README.md)

# sgcl::net::mqtt::broker::publish

```cpp
expected<void, io::error> publish(const message& m) const;
```

A message to the subscribers of its topic, as if a client had published it (retained when it says so): what a
program that embeds the broker announces itself.

## How it works

The payload and the correlation data are copied once, into a byte buffer of their size class, before a session
queue or the retained store sees them, and every session shares the copy: one copy a publication, never one a
subscriber. A whole string is copied as a piece or a vector is, so what the broker keeps never holds the larger
object a piece lies in, and a `vector<byte>` the program writes into after the call does not change what is
delivered. The broker's limits count
the message as [How it works](README.md#how-it-works) of the broker says.

## Parameters

| Parameter | Description |
|---|---|
| `m` | the [message](../message/README.md) |

## Return value

Nothing; `errc::topic_invalid` for a topic that is none; `errc::packet_too_large` for a string or binary field
(the topic, the content type, the response topic, the correlation data, a user property) past 65535 bytes, or a
message past the largest packet of MQTT; `errc::quota_exceeded` for a retained message past the broker's
`max_retained` or `max_retained_bytes` (the program's message counts in no share, `max_retained_per_client` or `max_retained_per_address`). On
an error nothing is sent.

## Complexity

Linear in the sessions and in the payload.

## Exceptions

`std::system_error` when the wake of a waiting task must start the scheduler's workers and a thread cannot be started
([async: The rules](../../../async/README.md#the-rules), 5): it comes after the message is retained, when it says so,
and queued for every session it goes to, each woken task queued for the workers' next start, and in place of the
result.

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
    net::mqtt::client c = net::mqtt::client::connect(url).value();
    c.subscribe("announcements");
    b.publish(net::mqtt::message("announcements", "maintenance at noon"));
    println("{}", c.receive()->text());
    c.disconnect();
    b.close();
    serving.wait();
}
```

Output:

```text
maintenance at noon
```

## See also

- [client::publish](../client/publish.md)
- [broker](README.md)
