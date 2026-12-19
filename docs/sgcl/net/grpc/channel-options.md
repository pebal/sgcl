[sgcl](../../README.md) › [net](../README.md) › [grpc](README.md) › [channel](channel/README.md) › options

# sgcl::net::grpc::channel::options

```cpp
#include <sgcl/net/grpc/channel.h>   // or <sgcl/net/grpc.h>

namespace sgcl::net::grpc {
    class channel {
    public:
        struct options {
            net::tls::config tls;
            duration timeout = duration::zero();
            grpc::metadata metadata;
            function<async::task<expected<crypto::secret_text, error>>()> credentials;
            bool credentials_over_plaintext = false;
            size_t max_receive = 4 * 1024 * 1024;
            size_t max_send = 0;
            bool web = false;
            optional<http::client> client;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::grpc::channel::options` is what a [channel](channel/README.md) is made with: the TLS of an `https://`
target, the defaults of its calls, the credentials of each call, the limits of the messages, gRPC-Web, and the HTTP
client under it. A plain struct, its fields set by name; the [constructor](channel/channel.md) without it takes its
defaults.

A token is a secret: `credentials` hands it out as a [crypto::secret_text](../../crypto/secret_text/README.md), the
whole value of the call's `authorization` field, and the call zeroes it once the request is made; `metadata` is for
what is not secret. The value goes as the HTTP request's `Authorization` secret, never a field
([http::request::set_authorization](../http/request/set_authorization.md)): the bytes of the HTTP/2 HEADERS frame
that carry it are zeroed once written (HPACK never indexes `authorization`, so no table of the connection keeps it),
and the request's copy once the call's head is answered.

## Member objects

| Member | Description |
|---|---|
| `tls` | an `https://` target's [TLS](../tls/config.md): the roots, a client certificate, the server's name; the system's roots by default |
| `timeout` | the timeout of a call whose [call_options](call_options.md) give none; zero, the default, none |
| `metadata` | sent with every call, before the call's own, on an `http://` (h2c) target too; nothing secret: a token goes by `credentials`, which is kept off plaintext |
| `credentials` | run before every call on an `https://` target (a token refreshed, Go's `PerRPCCredentials`): the value of the call's `authorization` field as written, `"Bearer <token>"`, a `crypto::secret_text`; empty for none; its error ends the call; zeroed once the request is made, the request's copy once the call's head is answered; none by default; see `credentials_over_plaintext` |
| `credentials_over_plaintext` | the `credentials` run and sent on an `http://` target (h2c, no TLS) too; false by default: there they are not run and nothing is sent, the call fails `unauthenticated`, as grpc-go refuses per-RPC credentials that need transport security on an insecure connection |
| `max_receive` | a response's message larger is `resource_exhausted`, checked on its length before its bytes; 4 MB by default, gRPC's |
| `max_send` | a request's message larger is `resource_exhausted`; 0, the default, no limit of its own: a message of 4 GiB or more, which a frame's 4-byte length cannot carry, is refused the same way whatever the setting |
| `web` | the calls as gRPC-Web (`application/grpc-web+proto`), over HTTP/1.1 for `http://` or HTTP/2 by ALPN for `https://`: unary calls and the server's streaming (a server behind a proxy that speaks it, Envoy's); false by default |
| `client` | the [http::client](../http/client/README.md) the calls go through (a `dial` of its own, a proxy); given, its fields are kept but HTTP/2, h2c for `http://`, no redirects and no decoding of the body, which gRPC needs; a fresh one without a proxy by default |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;

struct hello {
    string name;

    void describe(field_list& f) {
        f.add("name", name).number(1);
    }
};

int main() {
    net::grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", [](net::grpc::context ctx, hello h) {
        bool signed_in = ctx.metadata().get("authorization") == optional<string>("Bearer t0k3n");
        return hello{ctx.metadata().get("client-version").value_or("?") + (signed_in ? " signed in " : " ") + h.name};
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel::options o;
    o.metadata.set("client-version", "2.1");
    o.credentials = []() -> async::task<expected<crypto::secret_text, net::grpc::error>> {
        co_return crypto::secret_text("Bearer t0k3n");
    };
    o.credentials_over_plaintext = true;  // a loopback without TLS
    net::grpc::channel ch("http://" + l.local_endpoint().to_string(), o);
    println("{}", ch.call<hello, hello>("/demo.Greeter/Hello", {"Ann"})->name);
    srv.close();
}
```

Output:

```text
2.1 signed in Ann
```

## See also

- [channel](channel/README.md): the channel made with them
- [call_options](call_options.md): what one call changes
- [sgcl::net::grpc](README.md)
