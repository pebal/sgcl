[sgcl](../../../README.md) › [net](../../README.md) › [oauth2](../README.md) › [token_source](README.md)

# sgcl::net::oauth2::token_source::refresh, async_refresh

```cpp
expected<oauth2::token, error> refresh() const;                                // (1)
async::task<expected<oauth2::token, error>> async_refresh() const noexcept;    // (2)
```

The token refreshed now, whatever its expiry, and held from then on: for a resource server that refused it
(`invalid_token`) before it expired, the server having revoked it. The source asks for a new token as
[token](token.md) does for an expired one — of its refresh token ([config::refresh](../config/refresh.md)), or for a
source of credentials a new [client_credentials](../config/client_credentials.md) token. A refresh that fails returns
its error and leaves the token held as it was. Calls at once run one after the other, each an exchange of its own. The
source's [client](client.md) does this by itself.

- (1) Blocks the calling thread: the exchange runs on the scheduler and the thread waits for it. For a thread of the
  program, never a handler.
- (2) Returns a task that does the same: a handler writes `co_await tokens.async_refresh()`.

## Parameters

None.

## Return value

The new [token](../token/README.md), or the [error](../error/README.md) of the refresh.

## Complexity

One exchange with the server.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None: every failure is in the returned error.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/oauth2.h>
#include <sgcl/net.h>

#include <atomic>

using namespace sgcl;

int main() {
    std::atomic<int> asked{0};
    net::http::server as;  // the authorization server, here in the program
    as.route("POST /token", [&asked](net::http::request req, net::http::response_writer w) {
        w.write(R"({"access_token":"at-)" + to_string(++asked) + R"(","expires_in":3600})");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(as.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());
    net::oauth2::config cfg;
    cfg.endpoints.token = base + "/token";
    net::oauth2::token_source tokens = cfg.source();
    println("{}", tokens.token()->access_token.as_string_view());
    println("{}", tokens.refresh()->access_token.as_string_view());
    println("{}", tokens.token()->access_token.as_string_view());
    as.close();
}
```

Output:

```text
at-1
at-2
at-2
```

A refresh the server refuses leaves the token held:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/oauth2.h>
#include <sgcl/net.h>

#include <atomic>

using namespace sgcl;

int main() {
    std::atomic<int> asked{0};
    net::http::server as;  // the authorization server, here in the program
    as.route("POST /token", [&asked](net::http::request req, net::http::response_writer w) {
        if (++asked > 1) {
            w.set_status(400);
            w.write(R"({"error":"invalid_client"})");
            return;
        }
        w.write(R"({"access_token":"at-1","expires_in":3600})");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(as.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());
    net::oauth2::config cfg;
    cfg.endpoints.token = base + "/token";
    net::oauth2::token_source tokens = cfg.source();
    println("{}", tokens.token()->access_token.as_string_view());
    println("{}", tokens.refresh().error().message());
    println("{}", tokens.token()->access_token.as_string_view());
    as.close();
}
```

Output:

```text
at-1
invalid_client
at-1
```

## See also

- [token](token.md)
- [token_source](README.md)
