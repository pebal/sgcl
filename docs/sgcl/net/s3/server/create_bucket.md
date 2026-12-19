[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [server](README.md)

# sgcl::net::s3::server::create_bucket

```cpp
expected<void, error> create_bucket(string_view bucket, bool versioning = false) const;
```

A bucket made by the program, as CreateBucket makes one, with versioning on when asked.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `versioning` | versioning on |

## Return value

Nothing; `InvalidBucketName`, `BucketAlreadyOwnedByYou`, `InternalError` for the storage's failure.

## Complexity

Constant; a file written for a directory.

## Exceptions

`std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::server store(net::s3::storage::memory(), {});
    store.create_bucket("photos", true).value();
    println("{}", store.create_bucket("photos").error().code());
}
```

Output:

```text
BucketAlreadyOwnedByYou
```

## See also

- [storage::buckets](../storage/buckets.md)
- [server](README.md)
