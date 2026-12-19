[sgcl](../../README.md) › [encoding](../README.md) › [recurrence](README.md)

# sgcl::encoding::recurrence::recurrence

```cpp
recurrence() noexcept;                         // (1)
explicit recurrence(string_view text);         // (2)
template<size_t N>
explicit recurrence(const char (&text)[N]);    // (3)
recurrence(std::nullptr_t) = delete;           // (4)
```

1. `FREQ=DAILY`, nothing else: every day at the start's time.
2. The rule of a text written in the program: [parse](parse.md)`(text).value()`. The text is given as a
   [string_view](../../core/aliases.md), which every text converts to: a string or a piece of one, a `std::string`, a
   `char*` or a `const char*` up to its NUL.
3. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first,
   so an array filled to the brim has no NUL and is not read past its end. The better match for an array than (2), so
   an array never decays to a pointer read to its NUL.
4. Deleted: `encoding::recurrence(nullptr)` does not compile, nor does `encoding::recurrence(0)`, which would
   otherwise reach the text's view.

The copy and the move are the implicit ones and copy the handle.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the rule's text |

## Complexity

(1) Constant; (2–3) linear in the length of the text.

## Exceptions

- (1) None.
- (2–3) `bad_expected_access<encoding::error>` for a text that is no rule.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println(encoding::recurrence().to_string());
    println(encoding::recurrence("freq=weekly;byday=mo,fr").to_string());
}
```

Output:

```text
FREQ=DAILY
FREQ=WEEKLY;BYDAY=MO,FR
```

## See also

- [parse](parse.md)
- [sgcl::encoding::recurrence](README.md)
