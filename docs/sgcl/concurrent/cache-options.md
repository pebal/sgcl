[sgcl](../README.md) › [concurrent](README.md) › [cache](cache/README.md)

# sgcl::concurrent::cache\<Key, T, Hash, KeyEqual\>::options

```cpp
#include <sgcl/concurrent/cache.h>   // or <sgcl/concurrent.h>

namespace sgcl::concurrent {
    template<class Key, class T, class Hash, class KeyEqual>
    class cache {
    public:
        struct options {
            duration ttl = duration::zero();
            duration refresh_after = duration::zero();
            unsigned sample = DefaultSample;
            function<size_t(const Key&, const T&)> weight;
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::concurrent::cache<Key, T, Hash, KeyEqual>::options` is what the second [constructor](cache/cache.md) of a
[cache](cache/README.md) takes beside its capacity: the time to live and the sample of the first, the refresh of
[get_or_load](cache/get_or_load.md), and a weight function, which makes the capacity a weight: the map of a weighted
cache starts at 16 buckets and grows with what is put, where an unweighted one gets its buckets for the capacity when
it is built.

## Member objects

| Member | Description |
|---|---|
| `ttl` | the time to live of an entry from its last put; zero, the default, for none |
| `refresh_after` | the age past which get_or_load hands an entry out and loads it again in the background; zero, the default, for none |
| `sample` | the entries an eviction looks at, `DefaultSample` (8) by default |
| `weight` | the weight of an entry, `size_t(const Key&, const T&)`; empty, the default, for one per entry, the capacity a count; with one, the capacity is a weight, at most `INT64_MAX` in effect (`SIZE_MAX` a cache bounded by nothing a program can put), an entry heavier than the whole capacity is not put ([put](cache/put.md)) and the total never wraps |

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    concurrent::cache<string, string>::options o;
    o.ttl = 10min;
    o.refresh_after = 1min;
    o.weight = [](const string& key, const string& body) { return key.size() + body.size(); };
    concurrent::cache<string, string> responses(1 << 20, o);  // a megabyte of responses
    responses.put("/", "<html></html>");
    println("{} {}", responses.weight(), responses.capacity());
}
```

Output:

```text
14 1048576
```

## See also

- [cache](cache/README.md): what the options make
