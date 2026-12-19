[sgcl](../../README.md) › [core](../README.md) › [tracked_ptr](README.md)

# sgcl::tracked_ptr\<T\>::operator tracked_ptr\<void\>&, operator tracked_ptr\<const void\>&

```cpp
operator tracked_ptr<void>&() noexcept;                      // (1)
operator const tracked_ptr<void>&() const noexcept;          // (2)
operator tracked_ptr<const void>&() noexcept;                // (3)
operator const tracked_ptr<const void>&() const noexcept;    // (4)
```

Every `tracked_ptr<T>` is a `tracked_ptr<void>&` and a `tracked_ptr<const void>&`: the same word seen without its
type, a reference to the pointer itself, alive as long as the pointer is. [type](type.md), [is](is.md) and
[as](as.md) still work on it, since the type is the object's, not the pointer's.

- (1–2) The word as a `tracked_ptr<void>`, so a function taking a `tracked_ptr<void>&` takes any of them.
- (3–4) The word as a `tracked_ptr<const void>`. (4) is what a parameter `const tracked_ptr<const void>&` binds when
  it is given a `tracked_ptr<T>` of any `T`: the object itself, at its own address, with no pointer constructed, no
  barrier and no registration for the call; the copy, where the function keeps one, is the function's own.
- (1), (3) A store through the reference is a store into the pointer's word, with its barrier, and it may give the
  word an object of another type than `T`: these two belong to the containers of pointers.

A `tracked_ptr<void>` or a `tracked_ptr<const void>` by value is a new pointer, made through the converting
constructor (`T*` converts to `void*`): `tracked_ptr<const void>(p)` spelled at a call builds a temporary pointer
(its registration and its barrier, then its destructor at the end of the full expression) where the reference would
have served. The library never spells it, and `tools/lint_rules_grep.py` lists such a temporary in `sgcl/` and
`src/` (code P3).

## Parameters

None.

## Return value

This pointer, as a reference to a `tracked_ptr<void>` (1–2) or a `tracked_ptr<const void>` (3–4).

## Complexity

Constant.

## Exceptions

None.

## Notes

The containers of pointers store the word of (1): one type of node for every `T`. A slice's owner is the word of
(4): a container's `as_slice()` hands its own buffer's pointer to the slice, which copies it once.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

bool holds_int(const tracked_ptr<void>& p) {
    return p.is<int>();
}

// receives the caller's pointer itself, whatever its T
bool same_word(const tracked_ptr<const void>& p, const void* address) {
    return &p == address;
}

int main() {
    tracked_ptr number = make_tracked<int>(1);
    tracked_ptr<void>& ref = number;  // the same word
    tracked_ptr<void> copy = number;
    println("{} {} {}", ref.is<int>(), copy.is<int>(), holds_int(number));
    println("{}", same_word(number, &number));

    ref = nullptr;
    println("{}", number == nullptr);
}
```

Output:

```text
true true true
true
true
```

## See also

- [(constructor)](tracked_ptr.md): constructs the pointer, a `tracked_ptr<void>` from any of them
- [type](type.md): the type the object was created with
- [slice](../slice/README.md): an owner taken as `const tracked_ptr<const void>&`
- [sgcl::tracked_ptr\<T\>](README.md)
