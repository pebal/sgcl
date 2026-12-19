[sgcl](../../README.md) › [core](../README.md) › [box](README.md)

# sgcl::box\<T\>::box

```cpp
box() noexcept(/* see below */);                                       // (1)
template<class... A>
explicit box(std::in_place_t, A&&... a) noexcept(/* see below */);     // (2)
template<class U = T>
explicit(/* see below */) box(U&& value) noexcept(/* see below */);    // (3)
box(const box& o) noexcept(/* see below */);                           // (4)
box(box&& o) noexcept(/* see below */);                                // (5)
```

Makes the value, in the room of the `box` where the collector reads the memory (a stack, a managed object, a
coroutine's frame), in a managed object of its own anywhere else.

1. A value-initialized `T`: `box<T> b;`. Takes part only when `T` is default-constructible.
2. The value made from the arguments: `box<T> b(std::in_place, args...)`. Takes part only when `T` is constructible
   from them.
3. The value copied or moved in; `box b(value)` deduces `T`. Takes part only when `T` is constructible from `U&&`
   and `U` is neither a `box<T>` nor `std::in_place_t`; explicit when `U&&` does not convert to `T`.
4. A copy of the value of `o`, of its own.
5. The value of `o` moved in. Between two `box`es in unmanaged memory the object is handed over instead: the value
   is not moved, and `o` holds nothing after, to be destroyed or assigned to. Anywhere else `o` keeps what the
   move of `T` left in it.

- (1–5) are noexcept when the constructor of `T` they call is.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the arguments of the constructor of `T` |
| `value` | the value to copy or move in |
| `o` | the `box` whose value is copied (4) or moved (5) |

## Complexity

Constant, and the constructor of `T`; in unmanaged memory one managed allocation, but for the move (5) between two
`box`es there.

## Exceptions

What the constructor of `T` throws; none when it is noexcept. A `box` whose constructor throws holds nothing and
allocated nothing.

## Notes

A handle of the library is kept by (3), a copy of the handle, the same object: `box<io::file> log(io::open(p));`.
An `expected` goes in through its value, as the conversion takes it, its error thrown as `bad_expected_access`. A
handle made of arguments is made in place by (2): `box<io::buffered_reader> in(std::in_place, f);`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <vector>

using namespace sgcl;

struct Session {
    string user;
    int requests = 0;
};

int main() {
    std::vector<box<Session>> sessions;  // a std container: a tracked word may not lie here
    sessions.emplace_back(std::in_place, "ada");
    sessions.emplace_back(Session{"alan", 3});
    box copy = sessions[0];  // a Session of its own
    copy->requests = 5;
    println("{} {} {}", sessions[0]->requests, copy->requests, sessions[1]->user);

    box<Session> none;  // value-initialized
    println("{} {}", none->user.empty(), none->requests);
}
```

Output:

```text
0 5 alan
true 0
```

## See also

- [operator=](operator_assign.md): assigns the value
- [make_tracked](../make_tracked.md): the managed object a value in unmanaged memory lies in
- [sgcl::box\<T\>](README.md)
