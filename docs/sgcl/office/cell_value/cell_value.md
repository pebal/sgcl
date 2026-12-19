[sgcl](../../README.md) › [office](../README.md) › [cell_value](README.md)

# sgcl::office::cell_value::cell_value

```cpp
cell_value() noexcept;                                      // (1)
cell_value(double v) noexcept;                              // (2)
template<class I>
cell_value(I v) noexcept;                                   // (3)
template<std::same_as<bool> B>
cell_value(B v) noexcept;                                   // (4)
cell_value(const string& v) noexcept;                       // (5)
cell_value(const char* v);                                  // (6)
cell_value(const time::datetime& v) noexcept;               // (7)
cell_value(const office::formula& f) noexcept;              // (8)
cell_value(const cell_value& v, const office::style& s);    // (9)
template<class B>
cell_value(B&& v) = delete;                                 // (10)
```

1. Nothing: an empty cell, which a row writes as no cell at all.
2. A number.
3. An integer of any integral type but `bool` and `char`: `kind::integer`, or a `kind::number` for an unsigned value
   past `INT64_MAX`.
4. A boolean, of a `bool` alone: a pointer converts to `bool`, and this constructor does not take one, so a cell of
   `u8"text"`, `&n` or a function's name does not compile rather than make `TRUE`.
5. (6) A text.
7. A date and time: written as a serial of the 1900 date system, in a date format.
8. A formula, with its cached value.
9. The value `v` with the style `s`; a style given to an empty value writes an empty cell of that style.
10. No class whose implicit conversion picks `bool` among the arithmetic and the pointer types: an `operator bool`
    however qualified, inherited or a template of `bool` alone, an `operator bool&` or `operator const bool`, a
    conversion to an enumeration of `bool`, `std::vector<bool>::reference`, `std::atomic<bool>`, a bitset's reference.
    Such an argument, an lvalue, a const one or an rvalue, does not compile rather than make a number, and the program
    writes `bool(x)`, a boolean (4). Nor does a class converting to `double` that a choice between `bool` and `double`
    does not take as a double: one converting to an integer type, an enumeration or `long double`, or to both an `int`
    and a `double`; the program writes `int64_t(x)`, an integer (3), or `double(x)`, a number (2). One converting to a
    `float` or a `double` makes a number (2). A class converting to a pointer that is no text of char does not compile
    either. A class whose conversion picks another type, or none (an `explicit operator bool`, two conversions alike),
    is taken by the constructor of what it converts to, where one takes it: one converting to a `const char*`, which
    converts to `bool` too, makes a text (6). A text of the library or of the program is not refused here, nor a class
    derived from `cell_value`, which is copied as one.

None is `explicit`: each converts by itself, in a braced row too. The copy and the move are the implicit ones.

## Parameters

| Parameter | Description |
|---|---|
| `v` | the value |
| `f` | the [formula](../formula.md) |
| `s` | the [style](../style.md) |

## Complexity

Constant.

## Exceptions

(6) None but what making a string throws; the others none.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    office::cell_value big(uint64_t(1) << 63), small(-7), half(0.5);
    println(big.type() == office::cell_value::kind::number);
    println("{} {}", small.integer(), half.number());
    office::cell_value bold("Total", {.bold = true});
    println("{} {}", bold.text(), bold.style()->bold);
}
```

Output:

```text
true
-7 0.5
Total true
```

## See also

- [style](../style.md)
- [formula](../formula.md)
- [sgcl::office::cell_value](README.md)
