[sgcl](../README.md) › [net](README.md) › [udp](udp/README.md) › datagram

# sgcl::net::udp::datagram

```cpp
#include <sgcl/net/socket.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct udp {
        struct datagram {
            size_t size = 0;
            endpoint from;
            bool truncated = false;
            int ttl = -1;
            ip_address to;
        };
    };
}
```

`sgcl::net::udp::datagram` is what [receive_from](udp-socket/receive_from.md) says of a datagram it received: how
many bytes the buffer got, who sent it, whether it was longer than the buffer and cut, and, on a socket of
[listen_multicast](udp/listen_multicast.md), the IP TTL it came with and the address it was sent to. The bytes
themselves are in the buffer given to the receive. Go's `ReadFrom` returns the size and the sender as
`(n, addr, err)`, a datagram cut only through the flags of `ReadMsgUDP`, and the TTL and the destination through the
control messages of `golang.org/x/net/ipv4`; here they are fields. A plain value, trivially copyable.

## Member objects

| Member | Description |
|---|---|
| `size` | the bytes of the datagram in the buffer, at most its size; `0` by default |
| `from` | the sender, an [endpoint](endpoint/README.md); an IPv4 peer of a socket of both families is reported as IPv4 |
| `truncated` | the datagram was longer than the buffer, and the rest of it is lost (`MSG_TRUNC`); `false` by default |
| `ttl` | the IP TTL (IPv6: the hop limit) the datagram came with, 0 to 255, on a socket of [listen_multicast](udp/listen_multicast.md), which asks the system for it; `-2` when the socket asked and the system gave none with the datagram; `-1` by default: on a socket of [bind](udp/bind.md) or [connect](udp/connect.md), on one of a [simulated network](simulated_network/README.md), and on a system that refuses to give it. A protocol of the link tells by it that a datagram did not pass a router: multicast DNS takes a response with 255, or with `-1`, and drops one with another, `-2` among them (RFC 6762 §11) |
| `to` | the address the datagram was sent to, on a socket of [listen_multicast](udp/listen_multicast.md): the group, or this host's unicast address; an empty [ip_address](ip_address/README.md) by default, on the other sockets and when the system gives none. Multicast DNS ignores a query sent to this host's unicast address with a TTL other than 255 (RFC 6762 §5.5) |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::udp::socket server = net::udp::bind(":0");  // both families
    net::udp::socket client = net::udp::bind("127.0.0.1:0");
    net::endpoint to(net::ip_address::loopback_v4(), server.local_endpoint().port());
    client.send_to(string("twelve bytes").as_span(), to);
    client.send_to(string("short").as_span(), to);

    vector<byte> room(8);
    for (int i : range(2)) {
        net::udp::datagram d = server.receive_from(room).value();
        println("{} {} {}", d.size, d.truncated, d.from.address());
    }
}
```

Output:

```text
8 true 127.0.0.1
5 false 127.0.0.1
```

A socket of [listen_multicast](udp/listen_multicast.md) says the TTL each datagram came with and where it was sent;
one of [bind](udp/bind.md) says neither:

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

net::network_interface loopback() {
    vector<net::network_interface> all = net::interfaces().value();
    for (auto& i : all) {
        if (i.loopback && i.multicast) {
            return i;
        }
    }
    return {};
}

int main() {
    net::network_interface lo = loopback();
    net::udp::socket member = net::udp::listen_multicast("239.255.20.2:0", lo);
    string port = to_string(member.local_endpoint().port());

    net::udp::socket sender = net::udp::bind("127.0.0.1:0");
    sender.set_multicast_interface(lo);
    sender.set_multicast_ttl(255);
    sender.send_to(string("on the link").as_span(), net::endpoint("239.255.20.2:" + port));

    vector<byte> room(64);
    member.set_read_deadline(clock::now() + 2s);
    net::udp::datagram d = member.receive_from(room).value();
    println("{} bytes, TTL {}, to {}", d.size, d.ttl, d.to);

    member.send_to(string("back").as_span(), sender.local_endpoint());
    sender.set_read_deadline(clock::now() + 2s);
    println("TTL {}", sender.receive_from(room)->ttl);  // bind asks for none
}
```

Output:

```text
11 bytes, TTL 255, to 239.255.20.2
TTL -1
```

## See also

- [udp::socket](udp-socket/README.md): what receives it
- [receive_from, async_receive_from](udp-socket/receive_from.md): what gives it
- [listen_multicast](udp/listen_multicast.md): a socket that says the TTL
