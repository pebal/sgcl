[sgcl](../../README.md) › [txt](../README.md) › [transliterator](README.md)

# sgcl::txt::transliterator::transform

```cpp
expected<string, transform_error> transform(const string& text) const;
```

The text transformed: each step of the transform in turn over the whole text, each within its filter. A text not
valid UTF-8 is read with each bad byte as U+FFFD. A text that passes one of the call's bounds is the error, never a
text with its rest left as it was: a program that wants the string reads `.value()`, which throws
`bad_expected_access<transform_error>` on the error, or tests the result first.

## How it works

As [transliterator](README.md) says: a pass of rules runs a cursor over the text, the rules that may begin at the
code point at the cursor found by an index. The text is held as code points (4 bytes each, before and after the
cursor) during a pass and written back as UTF-8. A segment is kept as its place and copied only when its rule is
written; one the match did not take writes nothing. The call is bounded, every step and run together:

- the text grows to at most 32 times its code points and 1 Mi more;
- the work is at most 1 024 steps a code point of the text and 1 Mi, a step being an element of a pattern tried, a rule
  tried, a code point the cursor goes back over, each step's text, and a quarter step a quantifier of a text of rules,
  once a call, for the memos of its quantified runs (a room of 80 bytes a quantifier, zeroed; finding them costs
  nothing); the built-in transforms stayed below it over all of Unicode and the ICU test vectors, measured, not proved,
  since their tables prove no bound; a match the work cut short is the error wherever it stops, at the last code point
  of a pass or of a filter's run too, and a transform a rule calls (`&Any-Upper($1)`) that runs out of it answers the
  work's sentence;
- a rule applies at most 64 times at one place, and 16 times a code point of a pass's text (and 64), without the
  cursor moving on; a rule that deletes text of the pass not read before moves on, while deleting text the rules
  handed back through the cursor is no progress (`a > | b…b; b > ;` with 64 `b` stops at one place).

Past any of them the call answers [transform_error](../transform_error/README.md) with the reason `limit_exceeded`,
its [offset](../transform_error/offset.md) the byte of the text where the run being transformed began, its
[message](../transform_error/message.md) naming the bound. The bounds are for rules that hand what they wrote back to
themselves through the cursor, as a program's rules may: such a text is refused. Every built-in transform has been
run over the whole of Unicode and makes at most 21 code points of one at any step, under the growth bound of 32; that
is a measurement, not a promise, and [transliterator](README.md) says why each bound is where it is.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text |

## Return value

The text transformed, or a [transform_error](../transform_error/README.md) of the reason `limit_exceeded` when the
text passed a bound.

## Complexity

For each step, the sum over the places of the cursor of the rules tried there (those whose key may begin with its
code point) times the elements each matches, and the code points the cursor goes back over: linear in the text for
rules of fixed length and for a quantified code point or set, which is read once over its run; quadratic for a
context that scans the rest of the text at each place. At most 1 024 steps a code point of the text and 1 Mi for the
whole call, past which it answers the error.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::transliterator t("Han-Latin");
    println("{}", t.transform("重庆的银行").value());
    return 0;
}
```

Output:

```text
chóng qìng de yín xíng
```

Rules of the program's own that write a code point after the cursor, to be read again: each `a` becomes 32 `x` and a
`b`, which becomes 32 `y`, 64 code points of one. A text of 32 768 `a` stays within 32 times and 1 Mi; one more is
refused.

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto t = txt::transliterator::from_rules("a > xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx | b;\n"
                                             "b > yyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyy;").value();
    for (int n : {32768, 32769}) {
        auto made = t.transform(std::string(n, 'a'));
        if (made) {
            println("{}: {} bytes", n, made->size());
        } else {
            println("{}: {}", n, made.error().message());
        }
    }
    return 0;
}
```

Output:

```text
32768: 2097152 bytes
32769: transform: the text would grow past 32 times its length and 1 Mi code points
```

## See also

- [transliterate](../transliterate.md), [to_ascii](../to_ascii.md): the built-ins in one call
- [transform_error](../transform_error/README.md)
- [transliterator](README.md)
