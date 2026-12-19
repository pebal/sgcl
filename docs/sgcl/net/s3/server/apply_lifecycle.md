[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [server](README.md)

# sgcl::net::s3::server::apply_lifecycle, async_apply_lifecycle

```cpp
void apply_lifecycle() const;                            // (1)
async::task<> async_apply_lifecycle() const noexcept;    // (2)
```

The lifecycle rules applied now, as the timer applies them every `lifecycle_interval`: current versions past `expire_days` removed (a delete marker in a versioned bucket; a delete marker left alone removed), versions noncurrent past `noncurrent_expire_days` removed, uploads past `abort_multipart_days` aborted; an [event](../event.md) `expired` for each. `apply_lifecycle` waits on the calling thread; a task awaits `async_apply_lifecycle`.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the keys the rules name.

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
    net::s3::server store(net::s3::storage::memory(), {});
    store.create_bucket("photos").value();
    store.set_lifecycle("photos", {net::s3::lifecycle_rule{"all", "", 0, {}, {}}}).value();
    store.apply_lifecycle();
    println("done");
}
```

Output:

```text
done
```

## See also

- [set_lifecycle](set_lifecycle.md)
- [server](README.md)
