[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::abort_multipart, async_abort_multipart

```cpp
expected<void, error> abort_multipart(const string& bucket, const string& key,                // (1)
                                      const string& upload_id) const;
async::task<expected<void, error>> async_abort_multipart(string bucket, string key,           // (2)
                                                         string upload_id) const noexcept;
```

The upload aborted (AbortMultipartUpload): its parts dropped.

`abort_multipart` waits on the calling thread; a task awaits `async_abort_multipart`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `key` | the key |
| `upload_id` | the upload |

## Return value

Nothing; `NoSuchUpload`, `OperationAborted` while a complete of the upload runs or one of its parts is being recorded, the [error](../error/README.md).

After [close](close.md), an [error](../error/README.md) whose transport error is `io::errc::closed`, before any
request is sent.

## Complexity

One request.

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
    s3.abort_multipart("photos", "big.bin", id).value();
    println("{}", s3.list_multipart_uploads("photos")->size());
}
```

Output:

```text
0
```

## See also

- [create_multipart](create_multipart.md)
- [client](README.md)
