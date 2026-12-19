[sgcl](../../README.md) › [txt](../README.md) › [value](README.md)

# sgcl::txt::value::value

```cpp
value() noexcept = default;                                                  // (1)
value(std::nullptr_t) noexcept;                                              // (2)
template<std::same_as<bool> B>
value(B v) noexcept;                                                         // (3)
template<class T>
requires std::integral<T> && (!std::same_as<std::remove_cv_t<T>, bool>)
         && (!std::same_as<std::remove_cv_t<T>, char>)
         && (!std::same_as<std::remove_cv_t<T>, char32_t>)
value(T v) noexcept;                                                         // (4)
template<class T>
requires std::floating_point<T>
value(T v) noexcept;                                                         // (5)
value(const string& v) noexcept;                                             // (6)
value(string&& v) noexcept;                                                  // (7)
template<class T>
value(const T& v);                                                           // (8)
value(std::initializer_list<value> items) noexcept;                          // (9)
value(const req::declares<family::elements<value>> auto& items) noexcept;    // (10)
template<class B, class E>
requires req::declares<B, family::elements<value>>
explicit value(const expected<B, E>& items);                                 // (11)
value(span<const value> items) noexcept;                                     // (12)
value(char) = delete;                                                        // (13)
value(char32_t) = delete;                                                    // (14)
```

Makes a value. None of them but (11) is explicit, so a value is written as the thing it holds wherever one is
wanted.

- (1–2) Nothing, `value_kind::none`: what a name nobody gave answers to, written as nothing.
3. A truth, and only a `bool`: a template, so that no pointer and no array (a literal) reaches it by a conversion to
   `bool` ahead of the text.
4. A whole number, held as the widest one, `long long`; an unsigned one above `LLONG_MAX` is held as the real
   number nearest it, `value_kind::real`, rather than wrapped round into a negative one.
5. A real number, held as a `double`.
- (6–7) The text, kept as the string it is, shared and not copied.
8. Any other text, made a string: a piece of a string or another slice (copied; the whole of a string, at any length,
   is that string's object), a literal or another array of `char` (up to its first NUL or
   its end), a `char*` or a `const char*` (up to its NUL, a null pointer the empty text), a `std::string_view`, a
   `std::string`. Takes part for every type a text slice is made of but a string. One template for them, an exact
   match for each, so that a text converts to a value in one step where a value is copy-initialized
   (`{"title", "Sets"}` in an [object](../object/README.md)) and none of them is ambiguous between the string and the
   slice it could also become.
- (9–12) A list of the values, in order. `value v{"one"}` is therefore a list of one text, where `value v("one")` is
  the text; a list nested in an [object](../object/README.md) needs no type named, `{"tags", {"one", "two"}}`.
10. The values of a container that keeps them with their owner: a [vector](../../core/vector/README.md), a
    [dynamic_array](../../core/dynamic_array/README.md), a [slice](../../core/slice/README.md), or a class of the
    program's that declares [family::elements\<value\>](../../core/family/elements.md).
11. An [expected](../../core/expected/README.md) of such a container, passed whole (an `expected<vector<value>, E>`),
    taken as its value: copied as the container of (10) is, with no `*` at the call; without a value,
    `bad_expected_access<E>` with the error's message. Explicit, unlike (10): `value v(e)` takes it, and
    `value v = e`, or an argument for a parameter of type `value`, gets the same list through the expected's
    conversion to its value.
12. Any other contiguous values, an array on the stack.
- (10–12) The values are copied into the list, so the container may change afterwards.
- (13–14) Deleted: a character is a byte of UTF-8, not a number and not a truth, and is refused by name. Text is
  written as text, `"A"`, and a number as a number, `int('A')`.

## Parameters

| Parameter | Description |
|---|---|
| `v` | what the value holds |
| `items` | the elements of the list |

## Complexity

- (1–7) Constant.
- (8) Linear in the length of the text, which is copied; constant for the whole of a string, at any
  length.
- (9–12) Linear in the number of elements.

## Exceptions

- (8) `length_error` when the text passes 4 GiB, the most a string holds.
- (11) `bad_expected_access<E>` with the error's message when `items` holds no value.
- Otherwise none.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::value one("one");
    txt::value listed{"one"};  // a list of one text
    txt::value values[] = {nullptr, true, 42, 2.5, string("text"), {1, 2}};
    println("{} {}", int(one.kind()), int(listed.kind()));
    for (auto& v : values) {
        print("{} ", v);
    }
    println();
    return 0;
}
```

Output:

```text
4 5
 true 42 2.5 text [1, 2] 
```

## See also

- [list](../list/README.md), [object](../object/README.md): a list and a mapping written as data
- [value_kind](../value_kind.md)
- [sgcl::txt::value](README.md)
