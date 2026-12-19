[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [name_server](README.md)

# sgcl::net::dns::name_server::doh

```cpp
http::handler doh() const;
```

DNS over HTTPS (RFC 8484) as a handler, for a route of the program's own [http::server](../http/server/README.md),
beside its pages: `web.route("/dns-query", ns.doh())`. GET with `?dns=` (base64url) and POST of
`application/dns-message` (anything else 415, a body past 65535 bytes 413, a message that is no query 400, another
method 405); the answer `application/dns-message` with `Cache-Control: max-age=` its least TTL (a negative one its
SOA's; `no-store` for an error). The JSON form of Google's and Cloudflare's resolvers too: `?name=&type=` (and `do`,
`cd`), answered `application/dns-json`. The request's host and path are the hooks' `server_name` and `path`, so a
route `"/dns-query/"` serves per-profile paths. The fields are read when doh() is called, and the handler is made only
of fields that read: one that does not (an empty [tsig_key](../dns-tsig_key/README.md) in `update_keys` or
`transfer_keys`, a name that does not read) is the program's mistake, thrown at the call.

## Parameters

None.

## Return value

The handler.

## Complexity

Constant; each request linear in its answer.

## Exceptions

`std::invalid_argument` when a field does not read: its message `sgcl::net::dns::name_server::doh: ` followed by the
text of the error [serve](serve.md) gives for it (`dns serve an empty tsig key in update_keys: Invalid argument`).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>
#include <sgcl/net/tls.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    ns.put_zone(net::dns::zone("example.test.", {
        {.name = "www", .type = net::dns::type::a, .ttl = 300, .data = "192.0.2.10"},
        {.name = "www", .type = net::dns::type::aaaa, .ttl = 300, .data = "2001:db8::10"},
    }));
    net::http::server web;
    web.route("GET /hello", [](net::http::request, net::http::response_writer w) { w.write("hello"); });
    web.route("/dns-query", ns.doh());
    net::tls::config tls;
    tls.identities = {net::tls::identity(io::read_text("tests/net/tls_testdata/ecdsa.pem"),
                                         crypto::read_secret("tests/net/tls_testdata/ecdsa.key"))};
    net::listener l = net::tls::listen("127.0.0.1:0", tls);
    async::go(web.async_serve(l));

    string url = "https://" + l.local_endpoint().to_string() + "/dns-query";
    net::dns::options o = {.servers = {url}, .roots_pem = io::read_text("tests/net/tls_testdata/ca.pem")};
    println("{}", net::dns::lookup("www.example.test.", o).value()[0]);

    net::http::client client;
    client.tls.roots = crypto::x509::certificate_pool::from_pem(io::read_text("tests/net/tls_testdata/ca.pem"));
    println("{}", client.get(url + "?name=www.example.test&type=A")->text().value());
    web.close();
}
```

Output:

```text
192.0.2.10
{"Status":0,"TC":false,"RD":true,"RA":false,"AD":false,"CD":false,"Question":[{"name":"www.example.test.","type":1}],"Answer":[{"name":"www.example.test.","type":1,"TTL":300,"data":"192.0.2.10"}]}
```

## See also

- [serve_https](serve_https.md): a server of its own
- [http::server](../http/server/README.md)
- [sgcl::net::dns::name_server](README.md)
