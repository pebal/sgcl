[sgcl](../../README.md) › [txt](../README.md) › [regex](README.md)

# sgcl::txt::regex::compile

```cpp
static expected<regex, regex_error> compile(const string& pattern) noexcept;
```

Compiles a pattern the program only has where it runs — read from a file, typed by a user — and gives either the
regex or the reason it is not one. A pattern written into the program is better given to the
[constructor](regex.md), which the compiler checks.

The pattern is kept as the string it is, the one [pattern](pattern.md) gives back: a string is not copied, at any size.
Any other text converts to a string at the call: a piece of a string or another slice is copied (a slice of the whole of
a string is that string's object again, at any length), a literal or another array of `char` is read up to its first NUL
or its end, never past it, a `char*` or a `const char*` up to its NUL (a null pointer the empty pattern), a
`std::string` copied; a `std::string_view` does not convert by itself and comes as the copy the call spells,
`regex::compile(string(view))`.

## How it works

The pattern is read once into a tree, which is then written out as the program and dropped: a `{n,m}` spelled out, an
instruction of 16 bytes for each code point, class, place, branch or group end it asks for. The program's length is
counted off the tree first, in one pass over its nodes (4 bytes each while it counts), so a pattern past the limit is
refused before any of it is written and the program takes its exact room: `(x{100}){150}`, 13 bytes, 15 003
instructions, 240 KB, never the room a doubling would grow it to. While it compiles, the tree holds a node of 32 bytes
for each piece of the pattern (a character, a class, an escape, a quantifier, a group) beside the program. A class
(`[a-z]`, `\d`, `\p{Greek}`) is kept once for each text it is written in under the same `(?i)`: a pattern that writes
`[^\n\r]` twenty thousand times holds one class and twenty thousand instructions that read it. A class is its answer for
the 128 ASCII code points, worked out once when it is read, a few words for each item of it, and its items besides only
where it reaches past ASCII: 48 bytes while it compiles, and 16 for each item. Two texts of one class (`[ab]` and
`[ba]`) are two classes; each is bytes of the pattern, so what a pattern holds stays linear in its length. The program
is written in plain memory of the call's own and then copied once into managed memory, which the regex keeps and the
collector's trigger counts: 16 bytes an instruction, 32 a class and 16 an item of it, 12 a group name, each part one
block of the collector's size class or 64 KB pages that holds it, up to twice its bytes just past a class's edge ([How
it works](README.md#how-it-works)). The call gives the plain one back before it returns. At its end a compile holds the
program twice, and a regex let go of holds its copy until the collector takes it.

## Parameters

| Parameter | Description |
|---|---|
| `pattern` | the pattern, in the syntax below |

## Return value

The compiled regex, or a [regex_error](../regex_error/README.md): its [message](../regex_error/message.md) is
`sgcl::txt::regex: <the reason> (at byte <n> of the pattern)` and its [offset](../regex_error/offset.md) the byte
`n`.

## Complexity

Linear in the length of the pattern once a `{n,m}` is spelled out into instructions, and bounded by the limits
below: a pattern whose repetitions would make the compiler visit a million nodes is refused before it is.

## Exceptions

None. A text converted to the pattern's string at the call throws `length_error` there, before `compile` is called,
when it is longer than 4294967295 bytes, the most a [string](../../core/string/README.md) holds.

## Notes

### The syntax

| Element | Written |
|---|---|
| Literals | any code point, `\n \r \t \f \v \a \e \0`, `\xHH`, `\x{10FFFF}`, `\uHHHH`, `\UHHHHHHHH`, and `\` before any punctuation mark |
| `.` | one code point; a line feed only under `(?s)` |
| Classes | `[abc]`, `[a-z]`, `[^a-z]`, `[a-z0-9_]`, and the shorthands inside them |
| Shorthands | `\d` `\D` (Nd), `\w` `\W` (a letter, a number or `_`), `\s` `\S` (White_Space) |
| Properties | `\p{L}`, `\pL`, `\p{Lu}`, `\P{Nd}`, `\p{Uppercase_Letter}`, `\p{gc=Letter}`, `\p{Script=Cyrillic}`, `\p{sc=Grek}`, `\p{Old_Italic}`, `\p{Latn}`, `\p{Any}`, `\p{ASCII}`, `\p{Assigned}`: a general category by its code or its long name (and `LC` or `L&`, `Cased_Letter`, `punct`, `digit`, `cntrl`), a script by its name or its four-letter code, or one of the three of UTS #18; names and codes are compared without case, `_`, `-` and spaces (`\p{old italic}`, `\p{l-u}`) |
| Boundaries | `\b`, `\B` |
| Anchors | `^` `$` (the edges of the text, or of a line under `(?m)`), `\A`, `\z` |
| Groups | `( )`, `(?: )`, `(?<name> )` and Python's `(?P<name> )`; a name is a letter followed by letters, digits and underscores |
| Alternation | `a\|b\|c` |
| Quantifiers | `* + ? {n} {n,} {n,m}`, each with `?` after it for the lazy form; a `{` that does not begin a count (`a{,3}`, `a{x`) stands for itself |
| Flags | `(?i)` `(?m)` `(?s)`, `(?-i)`, `(?ims)`, `(?i:...)`: set from that point to the end of the group they stand in |

The walk is over code points: `.` takes one character however many bytes it is written in, `[а-я]` is a range of
Cyrillic letters, `\w` is a letter in any script, and no word boundary falls inside a character.

**Without regard to case**, `(?i)` is simple folding, one code point to one: `k`, `K` and the Kelvin sign are one
letter, `σ` and `ς` are one letter, the Turkish `İ` and `ı` each a letter of its own
([equal_fold](../../core/unicode/equal_fold.md)). A class holds under `(?i)` what a literal of each of its code
points would match: `(?i)[σ]` matches `ς`, `(?i)[a-z]` the long `ſ` and the Kelvin sign, as RE2's classes do; a
negated item, `\P{ASCII}` or `\P{Lu}`, is what the item under `(?i)` does not match, so `(?i)\P{ASCII}` matches
neither `k` nor the Kelvin sign. It is not the full folding of [fold_case](../fold_case.md), under which `ß` is
`ss`: one code point cannot become two in a matcher without the position in the text ceasing to mean anything.
`(?i)straße` matches `STRASSE` nowhere, and neither does it in RE2 or in Go.

### What is refused: no backtracking

A **backreference** — `\1` for "whatever group one matched" — and a **lookaround** — `(?=...)` for "and this holds
here too" — both need the engine to be able to go back and try again, and an engine that can go back can be made to
go back exponentially often. `(a+)+b` over thirty `a` and no `b` is a second of work in Perl and in Python; over
forty it is a fortnight. Every one of those is a denial of service waiting for a pattern or a text from outside the
program. So the parser refuses them by name, with the reason, and the same for the three constructs that exist to
cut a backtracking engine short and have nothing here to cut:

| Construct | Refused as |
|---|---|
| `\1` | a backreference |
| `(?=...)`, `(?!...)`, `(?<=...)`, `(?<!...)` | a lookahead or a lookbehind |
| `(?>...)` | an atomic group |
| `(?(1)...)` | a conditional group, a backreference by another name |
| `a++` | a possessive quantifier |

A malformed pattern is refused with what is wrong with it: a `(`, a `)` or a `[` without its pair, an empty class
(`]` alone is written `\]`), a `\` at the end, an escape this engine does not know, a quantifier with nothing to
repeat or on another quantifier, a count whose bounds are reversed, `m` below `n` (`a{2,1}`), a class range whose end comes
before its start, `\b` inside a class, a `\p` without a name or with one no general category and no script goes by,
an escape whose digits are no code point, a bad or repeated group name, a flag other than `i`, `m` and `s`.

### Where this parts company with Perl and Python

The answers are leftmost-first, as Perl's and Python's are. Only the time is different — and two things besides,
both in the same place.

A repetition **whose body can match nothing** is where they differ. Perl and Python stop such a loop the moment a
turn of it consumes nothing, which is how they keep from looping forever; a machine that carries every alternative
at once has no such danger and instead drops the turn that consumed nothing, because another thread has already
stood on that instruction at this position. So:

- `(?:a*|b)*` over `"aab"` finds `aab` here and `aa` there;
- `(a*)*` over `"aab"` matches `aa` in both, but group one holds `aa` here and the empty string after it there.

RE2 and Go part company with Perl in the same place, for the same reason. A body that must consume something
behaves everywhere alike.

Two smaller differences of definition: `$` is the end of the text, not the place before a last line feed (Python's
`$` is both; its `\Z` is what `$` and `\z` are here); and walking the occurrences of a pattern that can match
nothing, this engine moves on by a code point where Python tries the same position again demanding a wider match.

### Limits

| Limit | Value |
|---|---|
| Nesting of `(` and `[` | 200 levels |
| The `n` and `m` of `{n,m}` | 1000 |
| Capturing groups | 250 |
| Instructions, after `{n,m}` is spelled out | 20000 |
| Turns of the repetitions, spelled out | 100000 |
| Nodes visited by the compiler, a node again for every turn around it | 1000000 |

None of these is a limit of the algorithm; they are the line past which a pattern is likelier a mistake or an
attack than a question. Past the nesting, the counts or the groups `compile` says which; past any of the last three
it says the pattern spells out to more than the engine allows.

The nesting is read by a descent of calls, a level a group, and each level looks first at the stack the thread has
left: where it is under the library's reserve (32 KB in an optimized build, 64 KB in one with assertions, 256 KB
under a sanitizer), `compile` refuses the pattern as it refuses one past the 200 levels, at the byte where the group's
body begins, the message saying that the pattern is nested deeper than the thread's stack holds; nothing runs off the
end of the stack. How deep a small stack holds depends on the build: a level takes about 350 bytes of the stack
optimized and about 420 without optimisation, so on a thread of 128 KB an optimized build compiles the 200 levels
and one without optimisation refuses past about 150; the main thread (8 MB) and macOS's other threads (512 KB) hold
the 200 levels in every build without a sanitizer. [regex_set::compile](../regex_set/compile.md) refuses such a
pattern the same way; a literal, read again where the regex is constructed, ends the process with the reason
([the constructor](regex.md)).

A search holds, beside the text, two lists of the threads the pattern can have alive at once, each thread with the
places of its capturing groups: up to instructions × 2 × (groups + 1) × 8 bytes a list, some 75 MB each for a
pattern of 250 groups spelled out to 19000 instructions, taken only by a search that keeps that many threads
alive. A pattern from outside that is to search a long text is worth a look at its [program_size](program_size.md)
and [group_count](group_count.md) first.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto ok = txt::regex::compile("\\p{Lu}\\w+");
    println("{}", ok->find("powiedział Jan")->text());

    auto bad = txt::regex::compile("(a+)+\\1");
    println("{}", bad.error().message());
}
```

Output:

```text
Jan
sgcl::txt::regex: a backreference: this engine matches in time linear in the length of the text, carrying every alternative at once, and nothing in it can be asked to repeat what another part matched (at byte 5 of the pattern)
```

## See also

- [(constructor)](regex.md): a pattern written into the program, checked by the compiler
- [regex_error](../regex_error/README.md): the reason and its place
- [sgcl::txt::regex](README.md)
