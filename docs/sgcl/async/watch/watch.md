[sgcl](../../README.md) › [async](../README.md) › [watch](README.md)

# sgcl::async::watch\<T\>::watch

```cpp
watch();                                      // (1)
explicit watch(const T& value);               // (2)
explicit watch(T&& value);                    // (3)
template<class... A>
explicit watch(std::in_place_t, A&&... a);    // (4)
watch(const watch& other) noexcept;           // (5)
watch(watch&& other) noexcept;                // (6)
```

Makes a watch with its first value, version 0, or a second handle of a watch.

1. The first value is `T()`.
2. The first value is a copy of `value`.
3. The first value is `value`, moved.
4. The first value is made in place from `a...`.
- (5–6) The same cell as `other`: a copy of its word. A move copies the word too, and `other` stays the same watch.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the first value |
| `a` | the arguments of `T`'s constructor |
| `other` | the watch whose cell is shared |

## Complexity

- (1–4) Constant: the cell, the first value's object and the channel of a select case served at once.
- (5–6) Constant.

## Exceptions

- (1–4) What the constructor of `T` throws.
- (5–6) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct limits {
    int connections;
    int requests;
};

int main() {
    async::watch<int> counter;
    async::watch<string> name(string("primary"));
    async::watch<limits> caps(std::in_place, 100, 1000);
    async::watch<int> same = counter;
    same.send(5);
    println("{} {} {} {}", *counter.load(), *name.load(), caps.load()->requests, counter == same);
}
```

Output:

```text
5 primary 1000 true
```

## See also

- [send](send.md): the next value
- [operator==](operator_cmp.md): whether two watches are the same cell
- [sgcl::async::watch\<T\>](README.md)
