[sgcl](../../README.md) › [txt](../README.md)

# sgcl::txt::regex

```cpp
#include <sgcl/txt/regex.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class regex
    : public mixin::matcher<regex> {
    public:
        using families = sgcl::families<family::matcher>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::regex` is a compiled pattern in the style of RE2: everything a pattern can ask for here can be answered
in one pass over the text, and nothing else is offered. The time a match takes is the length of the text times the
length of the pattern, whatever the two are; there is no pattern and no text that costs more, and that is what the
class is for. A backreference, a lookaround, an atomic group, a conditional group and a possessive quantifier need
an engine that can go back and try again, and such an engine can be made to go back exponentially often: the
pattern refuses them by name, with the reason ([compile](compile.md#notes) gives the syntax, the refusals and
the limits).

The answers are leftmost-first, the ones Perl and Python give: the first branch of an alternation before the
second, a greedy quantifier taking what it can and a lazy one taking what it must. The machine is Pike's: every
alternative alive at once, in the order a backtracking engine would have tried them, so only the time is
different. Unlike `std::regex` there is no exponential case and no grammar to choose; unlike Go's `regexp`, whose
`MatchString` searches, [full_match](full_match.md) asks whether the whole text matches and
[contains](contains.md) whether some of it does.

The text is UTF-8 and the walk is over code points: `.` takes one character however many bytes it is written in,
`[а-я]` is a range of Cyrillic letters and not of bytes, `\w` is a letter in any script, and no word boundary falls
inside a character. The positions a [match](../match/README.md) reports are byte offsets, because a slice of a text is bytes
of it, and a match never begins or ends inside a character. Text that is not UTF-8 is read as Go's `regexp` reads
it: every byte of an ill-formed sequence is one U+FFFD, which `.` takes and a `U+FFFD` in the pattern matches.

## Rules

- A `regex` holds a `tracked_ptr` to its compiled program. A copy is one word and shares the program
  ([operator==](operator_cmp.md) says whether two are one); a moved-from regex is the same regex, a move of the word
  being a copy.
- **The empty handle.** A default-constructed regex holds none (`!re`): `operator bool` and `==` work on it, and
  every other operation throws `std::logic_error` ("sgcl::txt::regex: an operation on an empty handle
  (default-constructed)") at the call; a [regex_matches](../regex_matches/README.md) made over it is refused with
  `std::invalid_argument`. A regex is given to it by an assignment.
- A `regex` takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)),
  `atomic<txt::regex>` and `atomic_ref<txt::regex>`, compared by identity.
- Nothing in a `regex` changes after it is built, and each search keeps its own scratch: one `regex` may be used by
  any number of threads at once.
- A pattern written into the program is read where the program is compiled ([(constructor)](regex.md)), as
  the pattern of [format](../format.md) is: a pattern that cannot be one does not build. A pattern that arrives while
  the program runs goes through [compile](compile.md), which gives the `regex` or the reason in a
  [regex_error](../regex_error/README.md).
- There is no flags argument: a flag belongs in the pattern (`(?i)`, `(?m)`, `(?s)`), where whoever reads the
  pattern sees it, and it is spent where the program is built rather than branched on while the text is walked.
- Every member that takes a text takes it in the form its answer asks for, a [string](../../core/string/README.md) or
  a piece of one passing to each. A member that only reads the text and answers with nothing of it
  ([full_match](full_match.md), [contains](contains.md), [count](count.md), [replace](replace.md) and
  [replace_first](replace_first.md) with a replacement text, [group_index](group_index.md)) takes a
  [string_view](../../core/aliases.md), the standard's view: a string or a slice at no barrier, a `const char*` or
  `char*` up to its NUL, a null pointer or an array without a NUL no text there, as for `std::string_view`. A member
  whose answer is a piece of the text — a [match](../match/README.md) of [find](find.md), the pieces of
  [split](split.md), the range of [all](all.md) — takes it in a pair, a `const string&` and a `const string_slice&`,
  and holds it with the object the characters lie in, nothing copied (an empty piece of split, with no characters, is
  the empty slice and holds nothing): a string is taken whole as a slice of itself, a
  [slice](../../core/slice/README.md) as it is, and a literal or a `std::string` comes as a string made once at the
  call, a `std::string_view` as the copy the call spells, `re.find(string(view))`; a text of
  [family::text](../../core/family/text.md) with an `as_slice()` of its own is written `re.find(x.as_slice())`.
  [replace](replace.md) and [replace_first](replace_first.md) with a function, whose result is built text, take the
  text as a `const string_slice&` alone, a literal copied into a `string` by the caller, and give the function
  matches of it. [compile](compile.md), which keeps the pattern as a string, takes a `const string&`, and every other
  text but a view converts to one, a view as `string(view)`.

### What it is held to

Python's `re` is the oracle, over **3000 random patterns** asked for their first match, **800** for every match and
**600** for the pieces a split leaves, generated by `tools/unicode_tables.py` beside the module's other test files.
Only what the two are defined to answer the same way is compared; where they differ by design
([compile](compile.md#where-this-parts-company-with-perl-and-python)) the pattern is translated in the
generator or the case is left out, and both differences are asserted directly in a test of their own. The
generator's own first run did not return, because a pattern drawn at random from three atoms and a quantifier sends
`re` into an exponential search every few hundred draws; every question put to the oracle is now given a quarter of
a second.

Beside that: eight patterns a backtracking engine goes exponential on, each with a **hard limit in milliseconds** in
the test rather than an argument about why it should be fast; and a fuzzer of 60000 rounds under the address and
undefined-behaviour sanitizers through every entry point, over texts with lone continuation bytes, a truncated
sequence, an encoded surrogate, a Tibetan `0F73`, a final sigma, a sharp s and a Kelvin sign.

## How it works

A search runs the compiled program over the text once, every alternative alive at once (Pike's machine): at each
position a list of the threads still alive, a thread an instruction that reads a code point at the most, each with
the positions of the groups it has passed. A search takes one block for the program's visit marks and the stack of
its walk (a word for two instructions, two words for each split and group of the program), lent by the thread and kept
for the next search, and two lists of 16 threads in it; a list that runs out moves to a block of twice its threads.
The lists are held within max(1 MiB, 64 bytes a byte of the text): a search whose lists would pass it (many groups
and many threads alive) gives them back and goes in passes instead, first the match's two ends with no group carried
(at most 20 bytes a thread, a thread an instruction), then the groups from the match's start, as many in a pass as
the budget holds for the threads the first pass had. The thread that wins is the same whatever groups are carried,
so the answer is the same; the time is that of a search a pass. A pattern without groups, and every search that
keeps few threads alive, takes the one pass.

The compiled program lies in managed memory, which the collector's trigger counts: 16 bytes an instruction (20 000 at
most, 320 KB), 32 bytes a class and 16 an item of it, 12 a group name, and the run of bytes every match contains as a
string. Each part is one block, which the collector gives as the smallest of its size classes that holds it (from 16 to
65 520 bytes, each 1.33 to 2 times the one before) or, past 65 520 bytes, as whole 64 KB pages: a part takes up to twice
its bytes just past a class's edge (2 048 instructions take 65 520 bytes, 4 096 two pages, 131 072) and about its bytes
at the ceiling (five pages, 327 680 bytes). Measured, a compile allocates 828 bytes of managed memory for `a`, 33 516
for 2 047 instructions, 66 284 for 2 048 to 4 095 and 328 428 for 20 000. A regex let go of is garbage like any other,
and its program's bytes bring the collector's next cycle nearer as any allocation does; a loop that compiles patterns
from outside and drops them holds no more than the collector lets wait.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](regex.md) | a regex that holds none, a regex of a literal pattern checked by the compiler, or a copy that shares the program |
| `(destructor)` | drops the reference to the compiled program |
| [compile](compile.md) | `static`: compiles a pattern that arrives while the program runs, or says why it is not one |

#### Matching

| Function | Description |
|---|---|
| [full_match](full_match.md) | checks whether the whole text matches |
| [contains](contains.md) | checks whether the pattern matches somewhere in the text |
| [find](find.md) | the first match at or after a position |
| [all](all.md) | every match, as a range |
| [count](count.md) | the number of matches |

#### Replacing and splitting

| Function | Description |
|---|---|
| [replace](replace.md) | the text with every match replaced, by a template of `$` or by a function of the match |
| [replace_first](replace_first.md) | the text with the first match replaced, by a template or a function |
| [split](split.md) | the pieces of the text between the matches |

#### Observers

| Function | Description |
|---|---|
| [pattern](pattern.md) | the pattern as it was written |
| [group_count](group_count.md) | the number of capturing groups |
| [group_index](group_index.md) | the number of a named group |
| [program_size](program_size.md) | the number of instructions the pattern spelled out to |
| [operator bool](operator_bool.md) | whether the regex holds a pattern |

#### From txt::mixin::matcher

`regex` declares [family::matcher](../family/matcher.md), the patterns prepared once and asked of many texts,
and derives its provider ([mixin::matcher](../mixin/matcher/README.md)). The mixin's
`contains` is hidden by the class's own [contains](contains.md), which answers in the library without making a
match.

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two regexes share one compiled program |

## Complexity

A search is linear in the length of the text times the length of the pattern, for every pattern and every text.
A walk over every match ([all](all.md), [count](count.md), [replace](replace.md), [split](split.md)) is a search
from where the last match ended, and is quadratic in the length of the text at worst: the matches are leftmost and
first, so a search goes on past a match while an alternative listed before it may still match further on, and
`a.*Z|a` over a text of `a` walks the rest of the text for each `a` it finds. RE2 and Rust's regex have the same
bound; a program that walks the matches of a pattern from outside over a text from outside bounds the text.
Where every match must contain a run of bytes, the search skips to the places that run stands, by the same
Boyer–Moore–Horspool table [searcher](../searcher/README.md) uses or by `memchr` for a single byte; where there is no such run
it tests the bytes a match may begin with ([Benchmarks: regex](../benchmarks.md#regex)). Compiling is linear in the
length of the pattern once a `{n,m}` is spelled out into instructions, and bounded: the instructions, the turns of
the repetitions and the nodes the compiler visits each have a ceiling, past which [compile](compile.md) refuses
the pattern.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::regex date("(?<y>\\d{4})-(?<m>\\d{2})-(?<d>\\d{2})");
    string text = "spotkanie 2026-09-23, a potem 2026-12-01";

    if (auto m = date.find(text)) {
        println("{}: rok {}", m->text(), *m->group("y"));
    }
    for (const auto& m : date.all(text)) {
        println("{}: {}", m.begin_at(), m.text());
    }
    println("{}", date.replace(text, "${d}.${m}.${y}"));

    for (auto piece : txt::regex("\\s*,\\s*").split(text)) {
        println("[{}]", piece);
    }
}
```

Output:

```text
2026-09-23: rok 2026
10: 2026-09-23
30: 2026-12-01
spotkanie 23.09.2026, a potem 01.12.2026
[spotkanie 2026-09-23]
[a potem 2026-12-01]
```

## See also

- [regex_set](../regex_set/README.md): many patterns in one walk
- [match](../match/README.md): one match, its text, its place and its groups
- [regex_matches](../regex_matches/README.md): every match of a text, as a range
- [regex_error](../regex_error/README.md): why a pattern was refused, and where
- [searcher](../searcher/README.md): the search a pattern's literal run goes through
- [format](../format.md): the other pattern read by the compiler
- [fold_case](../fold_case.md): the full case folding, which `(?i)` is not
- [family::matcher](../family/matcher.md),
  [mixin::matcher](../mixin/matcher/README.md): the family it declares and its provider
