[sgcl](../../README.md) › [net](../README.md) › [simulated_network](../simulated_network/README.md) › [host](README.md)

# sgcl::net::simulated_network::host::run

```cpp
template<class T>
async::task<T> run(async::task<T> t) const;
```

Returns a task that runs `t` on this host: the connects, listens, binds and lookups `t` makes are the host's, and so
are those of every task `t` starts (spawned, awaited, given to `go`) — a server's accept loop and its connections, a
client's pool and its retries — with no change to their code. The host is an
[async::task_local](../../async/task_local/README.md) the tasks inherit, so `t` and what it calls never name it. The
returned task is started as any is: `co_await` from a task, [async::spawn](../../async/spawn.md), `.wait()` from a
thread, or [manual_clock::run](../../async/manual_clock/run.md).

## Parameters

| Parameter | Description |
|---|---|
| `t` | the task, not yet started |

## Return value

A task with `t`'s value.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed), at the call. What `t` throws, the returned task
throws.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

async::task<string> ask(net::http::client web) {
    auto r = co_await web.async_get("http://api/who");
    auto text = co_await r->async_text();
    co_return *text;
}

int main() {
    net::simulated_network sim;
    sim.install();
    auto api = sim.add_host("api");
    auto worker = sim.add_host("worker");
    net::http::server srv;
    srv.route("GET /who", [](net::http::request req, net::http::response_writer w) {
        w.write("you are " + req.remote_endpoint().address().to_string() + "\n");
    });
    net::listener l = api.run(net::tcp::async_listen(":80")).wait();
    auto serving = async::spawn(api.run(srv.async_serve(l)));

    net::http::client web;
    print("{}", *web.get("http://api/who")->text());
    net::http::client other;
    print("{}", worker.run(ask(other)).wait());
}
```

Output:

```text
you are 10.0.0.1
you are 10.0.0.3
```

## See also

- [main_host](../simulated_network/main_host.md): where code runs that runs on no host
- [async::task_local](../../async/task_local/README.md): what carries the host
- [sgcl::net::simulated_network::host](README.md)
