[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [sequence_set](README.md)

# sgcl::net::imap::sequence_set::sequence_set

```cpp
sequence_set() noexcept;                                   // (1)
sequence_set(uint32_t n) noexcept;                         // (2)
sequence_set(uint32_t first, uint32_t last) noexcept;      // (3)
sequence_set(const vector<uint32_t>& numbers) noexcept;    // (4)
explicit sequence_set(string_view text);                   // (5)
template<size_t N>
explicit sequence_set(const char (&text)[N]);              // (6)
template<std::same_as<std::nullptr_t> N>
sequence_set(N) = delete;                                  // (7)
```

1. An empty set.
2. One number; `net::imap::last` is `*`.
3. The range `first:last`, either end `net::imap::last` for `*`; a reversed range is the same range.
4. Every number of the list, sorted, consecutive ones joined into ranges.
5. The text, `"1:4,7,10:*"` or `"$"`, as a program writes it, given as a [string_view](../../../core/aliases.md), which
   every text converts to: a string or a piece of one, a `std::string`, a `char*` or a `const char*` up to its NUL.
6. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first, so
   an array filled to the brim has no NUL and is not read past its end. The better match for an array than (5), so an
   array never decays to a pointer read to its NUL.
7. Deleted: `net::imap::sequence_set(nullptr)` does not compile. A template, so that `net::imap::sequence_set(0)` is
   still (2), the number 0: `net::imap::last`, `*`.

## Parameters

| Parameter | Description |
|---|---|
| `n` | a number |
| `first`, `last` | the ends of the range |
| `numbers` | the numbers, in any order |
| `text` | the text |

## Complexity

- (1–3) Constant.
- (4) O(n log n) in the numbers.
- (5–6) Linear in the text.

## Exceptions

- (5–6) `std::invalid_argument` for a text that is no sequence set: [parse](parse.md) reads one that comes from outside.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/imap.h>

using namespace sgcl;

int main() {
    println("{}", net::imap::sequence_set(42).to_string());
    println("{}", net::imap::sequence_set(10, net::imap::last).to_string());
    println("{}", net::imap::sequence_set(sgcl::vector<uint32_t>{5, 3, 4, 9}).to_string());
    println("{}", net::imap::sequence_set("2,4:6").contains(5));
    char text[] = {'7', ':', '9'};  // no NUL: read to the end of the array
    println("{}", net::imap::sequence_set(text).to_string());
    println("{}", net::imap::sequence_set(0).to_string());
}
```

Output:

```text
42
10:*
3:5,9
true
7:9
*
```

## See also

- [parse](parse.md)
- [sequence_set](README.md)
