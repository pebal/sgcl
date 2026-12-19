[sgcl](../../README.md) › [async](../README.md) › [pool](README.md)

# sgcl::async::pool\<T\>::pool

```cpp
template<class F>
explicit pool(F make, pool_options options = {});                     // (1)
template<class F>
pool(F make, function<bool(T&)> check, pool_options options = {});    // (2)
pool(const pool& other) noexcept;                                     // (3)
pool(pool&& other) noexcept;                                          // (4)
```

1. A pool of what `make()` gives: a `T`, an `expected<T, E>`, or a task of either when `make` is a coroutine function;
   with the [options](../pool_options.md).
2. The same, with a health check: `check(r)` is asked of an idle resource before it is handed out, and `false` drops
   it.
- (1–2) No resource is made until a get needs one.
- (3–4) The same pool as `other`: a copy of its word. A move copies the word too.

## Parameters

| Parameter | Description |
|---|---|
| `make` | the function that makes a resource, of no arguments |
| `check` | the health check of an idle resource |
| `options` | the limits of the pool |
| `other` | the pool shared |

## Complexity

- (1–2) Constant: the state and `make` in a managed function.
- (3–4) Constant.

## Exceptions

- (1–2) `invalid_argument` when `max_size` is 0; what the move constructor of `F` throws.
- (3–4) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

struct session {
    bool open = true;
};

int main() {
    async::pool<session> a([] { return session(); });
    async::pool<session> b([] { return session(); }, [](session& s) { return s.open; },
                           {.max_size = 4, .max_idle_time = 30s});
    async::pool<session> c = b;
    println("{} {} {}", a.options().max_size, b.options().max_size, b == c);
}
```

Output:

```text
16 4 true
```

## See also

- [get](get.md): a resource out of the pool
- [pool_options](../pool_options.md): the options
- [sgcl::async::pool\<T\>](README.md)
