[sgcl](../../README.md) › [encoding](../README.md) › [plist](README.md)

# sgcl::encoding::plist::plist

```cpp
plist() noexcept;                                      // (1)
template<std::same_as<bool> B> plist(B b) noexcept;    // (2)
plist(int v) noexcept;                                 // (3)
plist(int64_t v) noexcept;                             // (4)
plist(uint64_t v) noexcept;                            // (5)
plist(double v) noexcept;                              // (6)
plist(const string& s) noexcept;                       // (7)
plist(const char* s) noexcept;                         // (8)
plist(const time::datetime& t) noexcept;               // (9)
template<class B> plist(B&& b) = delete;               // (10)
```

1. An empty dictionary, what a property list's file holds at its simplest.
2. A boolean, of a `bool` alone: a pointer converts to `bool`, and this constructor does not take one, so
   `plist(u8"text")`, `plist(&n)` or a function's name does not compile rather than make `true`.
- (3–5) An integer; one past `int64_t` is kept unsigned.
6. A real.
- (7–8) A string. A property list has no null: `plist(nullptr)` is (8), the empty string, and `plist(0)` the
  integer 0 (3).
9. A date, the instant of the time.
10. No class whose implicit conversion picks `bool` among the arithmetic and the pointer types: an `operator bool`
    however qualified, inherited or a template of `bool` alone, an `operator bool&` or `operator const bool`, a
    conversion to an enumeration of `bool`, `std::vector<bool>::reference`, `std::atomic<bool>`, a bitset's reference.
    Such an argument, an lvalue, a const one or an rvalue, does not compile rather than make a number, and the program
    writes `bool(x)`, a boolean (2). A class converting to a pointer that is no text of char does not compile either. A
    class whose conversion picks another type, or none (an `explicit operator bool`, two conversions alike), is taken by
    the constructor of what it converts to, where one takes it: one converting to a `const char*`, which converts to
    `bool` too, makes a string (8). A text of the library or of the program is not refused here, nor a class derived
    from `plist`, which is copied as one.

The copy and the move are the implicit ones and copy the handle.

## Parameters

| Parameter | Description |
|---|---|
| `b`, `v`, `s`, `t` | the value |

## Complexity

Constant; (7–8) linear in the size of the string.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::plist none;
    println("{} {} {}", int(none.type()), none.size(),
            encoding::plist(uint64_t(1) << 63).as_uint());
}
```

Output:

```text
0 0 9223372036854775808
```

## See also

- [array, dictionary](array.md)
- [sgcl::encoding::plist](README.md)
