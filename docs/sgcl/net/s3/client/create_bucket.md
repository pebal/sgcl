[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::create_bucket, async_create_bucket

```cpp
expected<void, error> create_bucket(const string& bucket) const;                         // (1)
async::task<expected<void, error>> async_create_bucket(string bucket) const noexcept;    // (2)
```

A new bucket, in the client's region (a LocationConstraint for any region but `us-east-1`). A name S3 refuses (3 to 63 of lower-case letters, digits, `.` and `-`, a letter or a digit at both ends, not an IPv4 address) is `InvalidBucketName` with status 0, before any request.

`create_bucket` waits on the calling thread; a task awaits `async_create_bucket`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |

## Return value

Nothing; `BucketAlreadyOwnedByYou`, `BucketAlreadyExists`, `InvalidBucketName`, the [error](../error/README.md).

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
    println("{}", s3.create_bucket("photos").error().code());
    println("{}", s3.create_bucket("No_Such").error().code());
}
```

Output:

```text
BucketAlreadyOwnedByYou
InvalidBucketName
```

## See also

- [remove_bucket](remove_bucket.md)
- [client](README.md)
