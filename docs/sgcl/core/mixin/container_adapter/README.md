[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md)

# sgcl::mixin::container_adapter\<D\>

```cpp
#include <sgcl/core/mixin/container_adapter.h>   // or <sgcl/core.h>

namespace sgcl::mixin {
    template<class D>
    class container_adapter;
}
```

`sgcl::mixin::container_adapter<D>` is the provider of
[family::container_adapter](../../family/container_adapter.md), the adapters of `std` over a container of the
library — [queue](../../queue/README.md), [stack](../../stack/README.md) and
[priority_queue](../../priority_queue/README.md): the elements kept in the protected member `c`, as `std` keeps
them, and taken from one end. It declares nothing: an adapter says what it is in its `families` line, and [the
family's page](../../family/container_adapter.md) says how a function takes the three alike. What the provider
carries is what the three write the same over `c`: [empty](empty.md) and [size](size.md).

The rest follows the end the adapter takes from and stays with the classes: `push`, `emplace` and `push_range` put
an element in (`push_back` of the container in a queue and a stack, a step of the heap in a priority queue), `pop`
removes the next one and returns nothing, `front` and `back` or `top` read it, `swap` exchanges two adapters. An
adapter is not a range: it has no iteration and declares none of the families of the ranges
([the mixins](../README.md)), as `std::queue` has no `begin`.

## Rules

- **The container's answer.** `empty()` and `size()` are the container's, and as `noexcept` as the container's are:
  for every container of the library they are, for a container of the program whose `empty` or `size` may throw
  they are not.
- **The adapter's size type.** `size()` returns the adapter's `size_type`, the container's `size_type`, whatever the
  container's `size()` returns.
- **Not the concurrent queues.** `pop` here removes the element and returns nothing, and an empty adapter is a
  precondition broken, as in `std`; the queues of [concurrent](../../../concurrent/README.md) wait in `pop` for an
  element and return it, and form a family of their own
  ([concurrent::family::queue](../../../concurrent/family/queue.md)). Neither family takes the other's members.
- **Copied only with its class.** The provider holds no state. Its default constructor is public, so an aggregate
  class of the program initializes its base with braces; its copy constructor and assignment are protected, so it is
  never taken by value, and an adapter copies as a whole.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## How it works

An empty base: an adapter keeps its size and layout, the container alone, and its copies and moves are as they were.
Both members are inline in the header and call the container's own `empty()` and `size()` through `c`, which the
adapter opens to the provider as a friend; no virtual call, and the code is the one the adapters' own bodies
compiled to.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The final class, which derives the provider and names itself as the argument (`class queue : public mixin::container_adapter<queue<T, Container>>`). It keeps its container in the protected member `c`, names the provider a friend, and gives `size_type`. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | the default constructor, public: a class of the program initializes its base with braces |
| `(copy constructor)`, `operator=` | protected: the provider is never taken by value |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether the adapter holds no element |
| [size](size.md) | the number of elements |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// An adapter of the program: an undo history over a vector; empty and size
// come from the provider over the protected container c
class history
: public mixin::container_adapter<history> {
    friend class mixin::container_adapter<history>;  // c, for empty and size

public:
    using value_type = string;
    using container_type = vector<string>;
    using size_type = size_t;
    using families = sgcl::families<family::container_adapter<string>>;

    void push(const string& step) {
        c.push_back(step);
    }

    void pop() {
        c.pop_back();
    }

    const string& top() const {
        return c.back();
    }

protected:
    vector<string> c;
};

int main() {
    history undo;
    println("{} {}", undo.empty(), undo.size());
    undo.push("type");
    undo.push("delete");
    undo.pop();
    println("{} {} {}", undo.empty(), undo.size(), undo.top());
}
```

Output:

```text
true 0
false 1 type
```

## See also

- [family::container_adapter](../../family/container_adapter.md): the family, its contract and its members;
  [req::declares](../../req/declares.md)
- [queue](../../queue/README.md), [stack](../../stack/README.md), [priority_queue](../../priority_queue/README.md): the
  adapters that derive it
- [concurrent::family::queue](../../../concurrent/family/queue.md): the queues shared by threads, whose `pop` waits
- [the mixins](../README.md), [the families](../../family/README.md)
- `tests/containers/families.cpp`
