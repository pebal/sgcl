[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::list_parts, async_list_parts

```cpp
expected<vector<part_info>, error> list_parts(const string& bucket, const string& key,                // (1)
                                              const string& upload_id) const;
async::task<expected<vector<part_info>, error>> async_list_parts(string bucket, string key,           // (2)
                                                                 string upload_id) const noexcept;
```

The parts of an upload sent so far (ListParts), every page.

`list_parts` waits on the calling thread; a task awaits `async_list_parts`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `key` | the key |
| `upload_id` | the upload |

## Return value

The [parts](../part_info.md); the [error](../error/README.md).

After [close](close.md), an [error](../error/README.md) whose transport error is `io::errc::closed`, before any
request is sent.

## Complexity

One request a thousand parts.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::server_options so;
    so.keys.push_back({"demo", "demo-secret", {}, true});
    net::s3::server store(net::s3::storage::memory(), so);
    net::http::test_server srv(store.handler());
    net::s3::client s3(srv.url(), {.credentials = {"demo", "demo-secret"}});
    s3.create_bucket("photos").value();
    auto id = s3.create_multipart("photos", "big.bin").value();
    s3.upload_part("photos", "big.bin", id, 2, string("second")).value();
    auto parts = s3.list_parts("photos", "big.bin", id).value();
    for (auto& p : parts) {
        println("{} {}", p.number, p.etag);
    }
}
```

Output:

```text
2 a9f0e61a137d86aa9db53465e0801612
```

## See also

- [part_info](../part_info.md)
- [client](README.md)
