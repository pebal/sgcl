[sgcl](../../README.md) › [txt](../README.md) › [regex](README.md)

# sgcl::txt::regex::regex

```cpp
regex() noexcept;                                // (1)
regex(const regex_literal& pattern) noexcept;    // (2)
regex(const regex& other) noexcept;              // (3), implicitly declared
regex(regex&& other) noexcept;                   // (4), implicitly declared
```

1. An empty regex, which holds no pattern: `!re`. `operator bool` and `==` work on it, and every other operation
   throws `std::logic_error` at the call; it is given a pattern by an assignment.
2. Constructs a regex from a pattern written into the program: a string literal, or any constant expression that
   converts to `std::string_view`. The pattern is read where the program is compiled, as the pattern of
   [format](../format.md) is, so `txt::regex re("(?<n>\\d+)\\s*(?i:kg)");` has no optional and no error to handle,
   and a pattern that cannot be one does not build. The compiler's message points at one of three sentences, which
   says why: a backreference or a lookaround, a pattern past one of the engine's limits, or a malformed pattern —
   [compile](compile.md) gives the same reason with the place in the pattern, for a pattern that only arrives while
   the program runs.
3. A regex of the same compiled program as `other`, copied as one word.
4. The same; `other` keeps holding the program, a move of the word being a copy.

Nothing the compiler read is kept: the program the machine runs is built again where the regex is constructed (2),
which costs a few hundred nanoseconds once. The pattern is read again there, under the net of the stack the thread has
left that [compile](compile.md#limits) describes: a literal nested deeper than that stack holds has no error to give
and ends the process with the reason (`sgcl::txt::regex: a literal pattern nested deeper than the thread's stack holds
…`), where it ran off the end of the stack before.

## Parameters

| Parameter | Description |
|---|---|
| `pattern` | the pattern, a constant expression; its syntax is on the page of [compile](compile.md#notes) |
| `other` | the regex whose compiled program this one shares |

## Complexity

- (2) Linear in the length of the pattern once a `{n,m}` is spelled out into instructions.
- (1, 3–4) Constant.

## Exceptions

None.

## Notes

The type of the parameter, `txt::regex_literal`, is a pattern written as a literal: it reads the pattern in its
`consteval` constructor, where the program is compiled, and a pattern that is not a constant expression does not
convert to it. A program writes the literal and never names the type; a pattern that is not a constant expression
goes through [compile](compile.md).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::regex weight("(?<n>\\d+)\\s*(?i:kg)");
    auto m = weight.find("paczka: 12 KG, list: 1 kg");
    println("{} -> {}", m->text(), *m->group("n"));
    // txt::regex bad("(a)\\1");  does not build: a backreference
}
```

Output:

```text
12 KG -> 12
```

## See also

- [compile](compile.md): a pattern that arrives while the program runs, and the syntax
- [operator bool](operator_bool.md): whether a regex holds a pattern
- [sgcl::txt::regex](README.md)
