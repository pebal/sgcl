[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [server](README.md)

# sgcl::net::s3::server::set_lifecycle

```cpp
expected<void, error> set_lifecycle(string_view bucket, const vector<lifecycle_rule>& rules) const;
```

A bucket's [lifecycle rules](../lifecycle_rule.md) set by the program, in place of those it had; none: removed.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `rules` | the rules |

## Return value

Nothing; `NoSuchBucket`, `InternalError`.

## Complexity

Linear in the rules.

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
    store.create_bucket("photos").value();
    net::s3::lifecycle_rule rule{"tmp", "tmp/", 1, {}, 1};
    println("{}", store.set_lifecycle("photos", {rule}).has_value());
}
```

Output:

```text
true
```

## See also

- [apply_lifecycle](apply_lifecycle.md)
- [server](README.md)
