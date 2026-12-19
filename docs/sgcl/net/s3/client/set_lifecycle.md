[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::set_lifecycle, async_set_lifecycle

```cpp
expected<void, error> set_lifecycle(const string& bucket,                                               // (1)
                                    const vector<lifecycle_rule>& rules) const;
async::task<expected<void, error>> async_set_lifecycle(string bucket,                                   // (2)
                                                       vector<lifecycle_rule> rules) const noexcept;
```

A bucket's lifecycle rules set (PutBucketLifecycleConfiguration), in place of those it had; none: the configuration removed.

`set_lifecycle` waits on the calling thread; a task awaits `async_set_lifecycle`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `rules` | the [rules](../lifecycle_rule.md) |

## Return value

Nothing; the [error](../error/README.md) (`NotImplemented` from a service that does not apply a rule).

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
    s3.set_lifecycle("photos", {net::s3::lifecycle_rule{"logs", "logs/", 30, {}, {}}}).value();
    println("{}", s3.lifecycle("photos")->size());
}
```

Output:

```text
1
```

## See also

- [lifecycle](lifecycle.md), [lifecycle_rule](../lifecycle_rule.md)
- [client](README.md)
