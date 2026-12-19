[sgcl](../README.md) › [async](README.md) › [delay_queue](delay_queue/README.md)

# sgcl::async::delay_queue\<T\>::key

```cpp
#include <sgcl/async/delay_queue.h>   // or <sgcl/async.h>

namespace sgcl::async {
    template<class T>
    class delay_queue {
    public:
        class key {
        public:
            key() noexcept;

            friend bool operator==(const key&, const key&) noexcept;
        };
    };
}
```

The key of an element of a [delay_queue](delay_queue/README.md), as [insert](delay_queue/insert.md) gives it: what
[reset](delay_queue/reset.md), [remove](delay_queue/remove.md) and [deadline](delay_queue/deadline.md) take to name the
element. A plain value of two 32-bit words, the element's slot and the slot's generation, copied freely and kept where
the program keeps its own data (a connection's state, a map from a request's id). It is valid until its element comes
out or is removed; after that every call refuses it, since the slot's generation has moved on: a key never names
another element than its own, until one slot was reused 2^32 times. The default key names no element, and is what
`insert` gives on a closed queue. `==` says whether two keys are the same key; a key is of the queue that gave it, and
another queue's key is refused or names another element of that queue.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::delay_queue<int> q;
    auto k = q.insert(7, 0ms);
    println("{}", k == async::delay_queue<int>::key());
    println("{}", q.receive().wait());
    println("{}", q.reset(k, 10ms));  // the element came out: the key is spent
    q.close();
    println("{}", q.insert(8, 0ms) == async::delay_queue<int>::key());
}
```

Output:

```text
false
7
false
true
```

## See also

- [insert](delay_queue/insert.md), [reset](delay_queue/reset.md), [remove](delay_queue/remove.md),
  [deadline](delay_queue/deadline.md)
- [sgcl::async::delay_queue\<T\>](delay_queue/README.md)
