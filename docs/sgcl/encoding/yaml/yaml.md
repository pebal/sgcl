[sgcl](../../README.md) › [encoding](../README.md) › [yaml](README.md)

# sgcl::encoding::yaml::yaml

```cpp
yaml() noexcept;                                      // (1)
yaml(std::nullptr_t) noexcept;                        // (2)
template<std::same_as<bool> B> yaml(B b) noexcept;    // (3)
template<class I> yaml(I v) noexcept;                 // (4)
yaml(double d) noexcept;                              // (5)
yaml(const string& s) noexcept;                       // (6)
yaml(const char* s) noexcept;                         // (7)
template<class B> yaml(B&& b) = delete;               // (8)
```

Constructs a scalar; a collection is made by [sequence](sequence.md) and [mapping](mapping.md), or read by
[parse](parse.md). None is `explicit`, so `mapping({{"port", 8080}})` takes the values as they are.

1. null; its [text](text.md) is empty.
2. null, of `nullptr`. A literal `0` is the integer 0 (4) and a literal text a string (7): neither is null.
3. A boolean, `true` or `false`, of a `bool` alone: a pointer converts to `bool`, and this constructor does not take
   one, so `yaml(u8"text")`, `yaml(&n)` or a function's name does not compile rather than make `true`.
4. An integer of any integral type but `bool` and the characters (takes part only for those), in decimal.
5. A float in its shortest digits, `.inf`, `-.inf`, `.nan`; an integral one with `.0`, so it reads back as a float.
6. A string; its characters shared, not copied.
7. A string of the characters up to the null.
8. No class whose implicit conversion picks `bool` among the arithmetic and the pointer types: an `operator bool`
   however qualified, inherited or a template of `bool` alone, an `operator bool&` or `operator const bool`, a
   conversion to an enumeration of `bool`, `std::vector<bool>::reference`, `std::atomic<bool>`, a bitset's reference.
   Such an argument, an lvalue, a const one or an rvalue, does not compile rather than make a number, and the program
   writes `bool(x)`, a boolean (3). A class converting to a pointer that is no text of char does not compile either. A
   class whose conversion picks another type, or none (an `explicit operator bool`, two conversions alike), is taken by
   the constructor of what it converts to, where one takes it: one converting to a `const char*`, which converts to
   `bool` too, makes a string (7). A text of the library or of the program is not refused here, nor a class derived from
   `yaml`, which is copied as one.

The copy and the move are the implicit ones and copy the handle.

## Parameters

| Parameter | Description |
|---|---|
| `b` | the boolean |
| `v` | the integer |
| `d` | the float |
| `s` | the string, UTF-8 |

## Complexity

Constant; (4), (5), (7) linear in the length of the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    for (encoding::yaml v : {encoding::yaml(), encoding::yaml(true), encoding::yaml(42), encoding::yaml(1.0),
                             encoding::yaml(0.1), encoding::yaml("text"), encoding::yaml("12")}) {
        print(v.to_string());
    }
}
```

Output:

```text
null
true
42
1.0
0.1
text
"12"
```

## See also

- [sequence](sequence.md), [mapping](mapping.md)
- [sgcl::encoding::yaml](README.md)
