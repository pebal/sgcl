[sgcl](../../../README.md) › [net](../../README.md) › [jsonrpc](../README.md) › [client](README.md)

# sgcl::net::jsonrpc::client::batch, async_batch

```cpp
expected<vector<expected<json, io::error>>, io::error> batch(const vector<batch_entry>& entries) const;                // (1)
async::task<expected<vector<expected<json, io::error>>, io::error>> async_batch(vector<batch_entry> entries) const;    // (2)
```

A batch in one POST: the outcomes of its calls in their order. The responses are matched to the calls by their ids:
a response of an id the batch did not send is passed over, a call answered twice is `errc::malformed` ("two
responses of the call") with neither answer taken, and a call not answered is `errc::malformed` ("no response of the
call"). An empty batch sends nothing and returns an empty vector.

`batch` waits on the calling thread; a task awaits `async_batch`.

## Parameters

| Parameter | Description |
|---|---|
| `entries` | the calls and notifications |


## Return value

The calls' outcomes; the POST's own failure; the error of a batch the server refuses whole (one error object without
an id: past its limit of a batch, §6).

## Complexity

A round trip. Matching sorts the responses' ids once and searches them, O(n log n) in the response's elements: no
table is keyed by ids the server chose, so no choice of ids makes the matching slower.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/jsonrpc.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::jsonrpc::methods m;
    m.add("add", [](const encoding::json& p) -> expected<encoding::json, net::jsonrpc::error> {
        return encoding::json(p[0].as_int(0) + p[1].as_int(0));
    });
    net::http::server srv;
    srv.route("POST /rpc", [m](net::http::request r, net::http::response_writer w) { return m.async_serve(r, w); });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::jsonrpc::client rpc(string::concat("http://", l.local_endpoint().to_string(), "/rpc"));
    auto r = rpc.batch({{"add", encoding::json::array({1, 1})}, {"add", encoding::json::array({2, 2})}}).value();
    println("{} {}", r[0]->to_string(), r[1]->to_string());
    srv.close();
    serving.wait();
}
```

Output:

```text
2 4
```

## See also

- [batch_entry](../batch_entry.md)
- [client](README.md)
