[sgcl](../../README.md) › [txt](../README.md) › [transliterator](README.md)

# sgcl::txt::transliterator::from_rules

```cpp
static expected<transliterator, transform_error> from_rules(const string& rules,
                                                            const string& id = string("Custom"));
```

A transform of rules in UTS #35's syntax (Part 2, 10.3), statements ended by `;`, `#` a comment to the line's end:

| Rule | Meaning |
|---|---|
| `a > b;` `a → b;` | `a` becomes `b` (forward); `<`, `←` the other way; `<>`, `↔` both |
| `x { a } y > b;` | `a` where `x` is before it and `y` after: the contexts are not changed |
| `^ a > b;`, `a } $ > b;` | at the text's start, at its end |
| `a > b | c;` | the cursor: after the rule, `c` is read again |
| `@@| a`, `a |@@` | the cursor moved back into the text before, or past text after |
| `(a+) b > $1;` | a segment and what it matched, `$1` to `$9`; one the match did not take is empty (`(a)? b > \[$1\];` over `abb` is `[a][]`, as in ICU 78) |
| `a* b+ c?` | quantifiers, matched as far as they go and never given back; a quantified segment that matched nothing ends its repetition, counted once as an empty segment: `a(b*)+ > x;` over `ad` gives `xd`, as ICU does |
| `[a-z]`, `[^…]`, `[[:Latin:] & [:Ll:]]`, `[x - [y]]`, `\p{Lu}`, `[{ch}]`, `[$]` | sets: ranges, complement, intersection, difference, properties (scripts, categories, `ccc=`, PropList's), strings, the text's ends |
| `$name = …;`, `$name` | a variable, used after it is defined |
| `'…'`, `\u0041`, `\x{1F600}` | quoted text, escapes (in a set an apostrophe is itself) |
| `:: NFD;`, `:: [:Latin:] Lower;`, `:: NFD (NFC);` | another transform as a step, its filter, its inverse |
| `:: [set];` first, `:: ([set]);` last | the filter of the whole, and of its inverse |
| `&Any-Upper($1)` | a transform of what is written inside |

## How it works

The rules are read once into passes (the conversion rules between two `::` steps are one pass), each rule's patterns
into elements and its sets into ranges of code points, and indexed by the first code point a key may take (at most 64
code points, or the low bytes of more, a rule; the index holds at most 8 bytes a code point of the rules and 64 KiB, a
rule past it tried everywhere). A variable is defined once, before its use, and read once for each way it is used — as
text written, as a set, as a pattern (once for each number of segments before it where it has segments of its own) —
every use referring to what was read; one copy of each distinct set is kept. Each step of the transform holds its filter
(`:: [:Latin:] Lower;`) by one word, null where it has none, the filter a managed record of its own, one for every step
of the same filter: a `:: Lower;` step is about 140 bytes of managed memory, the two ways together.

A set's members are read left to right, each joined to what is before it by the union, `&` or `-`. The members of a
union are gathered as they come and merged into those merged before once they outweigh them, so a set of n members is
sorted in n log n, whatever its members are (code points, ranges, strings, sets). A run of `&` and `-` is kept as what
it meets and what it takes away and applied once to all before it, where a member of the union follows or the set ends;
the sets of `&` of a run are met two by two, each pair of the same count of sets, so that each takes part in log k meets
of k. `&` and `-` cost the members of the shorter side times the log of the longer's (and what they make). A set a use
does not change — a variable's (`[$v]`, `[[$v]]`, `$v`), a property's (`[:L:]`, `\P{L}`, made once for the process with
its complement), a filter — is referred to, not copied, and what a key may begin with is found at most three times for
each distinct set, however many rules use it. A set combined with other members is walked at each such use, so the work
of a compile's sets is counted: 64 steps (a range or a string passed, and each code point of the strings a union
gathers) a code point of the rules and 16 Mi; the built-in rules take 22.8 a code point at most. Lifting the bound
would take sets combined without walking them: a combination kept as its parts, the parts shared, and a run applied to
such a set where it is matched.

Rules from outside the program are read within bounds: 1 MiB of text, 65 536 rules and `::` steps, sets, groups,
variables and calls nested 64 deep (a variable read in the next one's definition counted a level, so a chain of
definitions each using the one before is as deep as it is long), nine segments, what they compile to at most 48 bytes
a code point of them and 1 MiB (sets of properties combined, each distinct, and the sets the variables and the
filters keep count in it), and the work of their sets as above; past a bound the rules are refused, the error's
`why()` `rules` and its message naming the bound. The inverse is the same rules read the other way.
Rules that hand what they wrote back to themselves through the cursor are accepted here; a text that makes them grow or
stall past the bounds of [transform](transform.md) is refused there, by its error.

## Parameters

| Parameter | Description |
|---|---|
| `rules` | the rules |
| `id` | its [id](id.md) |

## Return value

The transform, or a [transform_error](../transform_error/README.md): the byte of the rules where the reading stopped,
and why.

## Complexity

Linear in the rules: a variable is read once for each way it is used (and, as a pattern with segments of its own,
once for each number of segments before it, nine at most), a set n log n in its members, a run of k sets of `&` n log
k in theirs. A set referred to costs nothing at a use that does not change it; one combined with other members costs
its size at each such use, and a run of `&` and `-` after a member of the union costs the size of all before it: both
within the work of the sets, 64 steps a code point of the rules and 16 Mi.

## Exceptions

None.

## Notes

A key that can match nothing at all (`a* > y;`) matches nothing at every place before the end of the text, and a
transform that reaches such a place ends at its bound of work with `limit_exceeded` ([transform](transform.md)); the
empty text answers `""` and a text the key consumes to its end answers normally (`aaa` is one `y`), since the key is not
tried at the end. ICU 78 writes its output over and over up to a cap of its own (`a* > y;` over `cce` is 65 `y`s before
`cce`, over `aaa` 65 `y`s, over the empty text 17). It is the one difference from ICU 78 that random rules of segments,
sets and quantifiers over the letters `a` to `d` show: of 20 000 such rules, 15 932 transform their texts as `uconv`
does, and the 4 068 whose key can match nothing end at the bound.

Of 3 000 random sets of code points, ranges, strings, properties, variables, nested sets, complements, `&` and `-`,
every one matches as in ICU 78. The library reads two forms ICU 78 refuses (`U_MALFORMED_SET`): a range of one code
point, `[a-a]`, is that code point, and a code point or a string beside `&` or `-`, `[[ab] - c]`, is the set of it. A
complement holds no strings, as in ICU 78: `[^{ab}a]` holds neither `ab` nor `a`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto t = txt::transliterator::from_rules(
        "$vowel = [aeiou];\n"
        "$vowel { s } $vowel > z;   # s between vowels\n"
        "ph > f;\n").value();
    println("{}", t.transform("phase rose").value());
    auto bad = txt::transliterator::from_rules("a > b;\nc > [d];");
    println("{}: {}", bad.error().offset(), bad.error().message());
    return 0;
}
```

Output:

```text
faze roze
11: a set where text is written
```

## See also

- [find](find.md)
- [transliterator](README.md)
