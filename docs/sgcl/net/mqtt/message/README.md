[sgcl](../../../README.md) › [net](../../README.md) › [mqtt](../README.md)

# sgcl::net::mqtt::message

```cpp
#include <sgcl/net/mqtt/types.h>   // or <sgcl/net/mqtt.h>

namespace sgcl::net::mqtt {
    struct message {
        string topic;
        slice<const byte> payload;
        mqtt::qos qos = mqtt::qos::at_most_once;
        bool retain = false;
        duration expiry = {};
        bool utf8 = false;
        string content_type;
        string response_topic;
        slice<const byte> correlation_data;
        vector<pair<string, string>> user_properties;
        vector<uint32_t> subscription_ids;

        message() = default;
        template<class B> requires req::declares<B, sgcl::family::bytes>
        message(const string& topic, const B& payload, mqtt::qos q = mqtt::qos::at_most_once,
                bool retain = false) noexcept(noexcept(slice<const byte>(payload)));
        message(const string& topic, span<const byte> payload,
                mqtt::qos q = mqtt::qos::at_most_once, bool retain = false) noexcept;
        message(const string& topic, string_view payload, mqtt::qos q = mqtt::qos::at_most_once,
                bool retain = false) noexcept;
        message(const string& topic, std::nullptr_t, mqtt::qos q = mqtt::qos::at_most_once,
                bool retain = false) = delete;

        string text() const;

        friend bool operator==(const message&, const message&) noexcept = default;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::mqtt::message` is an application message, both ways: what [publish](../client/publish.md) sends and
[receive](../client/receive.md) gives. Its topic, payload, QoS and retain flag, and MQTT 5's properties — left empty
and not sent under 3.1.1. A plain value of its fields. Its payload and its correlation data are bytes, each a
[slice](../../../core/slice/README.md) that holds the object they lie in: of a message received, a string of its
own, which [text](text.md) gives back with no copy; of a message the program makes, what it was made of
([constructor](message.md)).

## Rules

- A copy of a message shares its payload and its correlation data; a reply that echoes the correlation data of a
  request shares it, no copy. A piece of a larger object keeps the whole object alive for as long as the message
  holds it, and a message made of a `vector<byte>` shares the vector, not a snapshot of it.
- A received payload is a string, so it takes a string's size class (1300 bytes take 1944): the price of a
  [text](text.md) with no copy.
- `==` compares every field, the payload and the correlation data by their bytes.

## Member objects

| Member | Description |
|---|---|
| `topic` | the topic |
| `payload` | the payload, a `slice<const byte>` with the object that keeps its bytes |
| `qos` | the [qos](../qos.md) it is published or delivered at |
| `retain` | kept by the broker for later subscribers (published); a retained message given at subscribe (received) |
| `expiry` | the Message Expiry Interval, whole seconds: a message not delivered within it is dropped; received, what is left of it; zero: none |
| `utf8` | the Payload Format Indicator: the payload is UTF-8 text (the broker checks it) |
| `content_type` | a MIME type of the payload |
| `response_topic` | where a request's answer goes |
| `correlation_data` | what ties an answer to its request: bytes, a `slice<const byte>` as the payload is |
| `user_properties` | names and values of the application's own, in their order |
| `subscription_ids` | received: the identifiers of the subscriptions it matched |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](message.md) | an empty message, or one of a topic and a payload |
| [text](text.md) | the payload as text |
| [operator==](operator_cmp.md) | whether two messages are equal |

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
    c.subscribe("rpc/calc");
    net::mqtt::message m("rpc/calc", "{\"op\":\"add\",\"a\":2,\"b\":3}");
    m.content_type = "application/json";
    m.response_topic = "rpc/replies/42";
    m.user_properties.push_back({"trace", "abc"});
    c.publish(m);
    net::mqtt::message got = c.receive().value();
    println("{} {} {}", got.content_type, got.response_topic, got.user_properties[0].second);
    c.disconnect();
    b.close();
    serving.wait();
}
```

Output:

```text
application/json rpc/replies/42 abc
```

## See also

- [publish](../client/publish.md), [receive](../client/receive.md)
- [slice](../../../core/slice/README.md), [family::bytes](../../../core/family/bytes.md): what the payload is and
  what it is made of
- [mqtt](../README.md)
