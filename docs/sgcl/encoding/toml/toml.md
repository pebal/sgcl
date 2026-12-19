[sgcl](../../README.md) › [encoding](../README.md) › [toml](README.md)

# sgcl::encoding::toml::toml

```cpp
toml() noexcept;                                                               // (1)
template<std::same_as<bool> B> toml(B b) noexcept;                             // (2)
template<class I> toml(I v) noexcept(std::is_signed_v<I> || sizeof(I) < 8);    // (3)
toml(double d) noexcept;                                                       // (4)
toml(const string& s) noexcept;                                                // (5)
toml(const char* s) noexcept;                                                  // (6)
toml(const time::datetime& t) noexcept;                                        // (7)
toml(const time::date& d) noexcept;                                            // (8)
template<class B> toml(B&& b) = delete;                                        // (9)
```

Constructs a value; an array and a table are made by [array](array.md) and [table](table.md), a local time and a local
date-time by [local_time](local_time.md), or read by [parse](parse.md). None is `explicit`, so
`table({{"port", 8080}})` takes the values as they are.

1. An empty table: the empty document.
2. A boolean, `true` or `false`, of a `bool` alone: a pointer converts to `bool`, and this constructor does not take
   one, so `toml(u8"text")`, `toml(&n)` or a function's name does not compile rather than make `true`.
3. An integer of any integral type but `bool` and the characters (takes part only for those), in decimal. TOML's
   integers are 64-bit signed: an unsigned value past `INT64_MAX` is refused, as it would be written as a text
   [parse](parse.md) refuses; `noexcept` for every type but the unsigned ones of 64 bits.
4. A float in its shortest digits, `inf`, `-inf`, `nan`; an integral one with `.0`, so it reads back as a float.
5. A string; its characters shared, not copied.
6. A string of the characters up to the null. TOML has no null: `toml(nullptr)` is this, the empty string, and
   `toml(0)` the integer 0 (3).
7. An offset date-time: the instant as the clock of its zone shows it, with that zone's offset at it (`Z` for
   UTC), the fraction of a second to its last digit that is not 0.
8. A local date.
9. No class whose implicit conversion picks `bool` among the arithmetic and the pointer types: an `operator bool`
   however qualified, inherited or a template of `bool` alone, an `operator bool&` or `operator const bool`, a
   conversion to an enumeration of `bool`, `std::vector<bool>::reference`, `std::atomic<bool>`, a bitset's reference.
   Such an argument, an lvalue, a const one or an rvalue, does not compile rather than make a number, and the program
   writes `bool(x)`, a boolean (2). A class converting to a pointer that is no text of char does not compile either. A
   class whose conversion picks another type, or none (an `explicit operator bool`, two conversions alike), is taken by
   the constructor of what it converts to, where one takes it: one converting to a `const char*`, which converts to
   `bool` too, makes a string (6). A text of the library or of the program is not refused here, nor a class derived from
   `toml`, which is copied as one.

The copy and the move are the implicit ones and copy the handle.

## Parameters

| Parameter | Description |
|---|---|
| `b` | the boolean |
| `v` | the integer |
| `d` | the float, or the date |
| `s` | the string, UTF-8 |
| `t` | the instant and its zone |

## Complexity

- (1–2) Constant.
- (3–8) Linear in the length of the text.

## Exceptions

- (3) `invalid_argument` when `v` is past `INT64_MAX` (an unsigned type of 64 bits).
- (1–2), (4–8) None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    encoding::toml v = encoding::toml::table({
        {"flag", true}, {"count", 42}, {"ratio", 1.0}, {"name", "app"},
        {"when", time::datetime::from_unix(1791271800, time::zone::fixed(2 * hour))},
        {"day", time::date(2026, 10, 6)}});
    print(v.to_string());
}
```

Output:

```text
flag = true
count = 42
ratio = 1.0
name = "app"
when = 2026-10-06T09:30:00+02:00
day = 2026-10-06
```

## See also

- [array](array.md), [table](table.md), [local_time](local_time.md)
- [sgcl::encoding::toml](README.md)
