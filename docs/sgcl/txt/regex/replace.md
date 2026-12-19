[sgcl](../../README.md) › [txt](../README.md) › [regex](README.md)

# sgcl::txt::regex::replace

```cpp
string replace(string_view text, string_view with) const;    // (1)
template<class F>
string replace(const string_slice& text, F&& f) const;       // (2)
```

Returns the text with every match of the pattern replaced, the matches never overlapping. In the replacement:

| Written | Stands for |
|---|---|
| `$1`, `$12` | what that group matched |
| `${1}`, `${name}` | what that group, by number or by name, matched |
| `$0` | the whole match |
| `$$` | a dollar |

A group the pattern does not have, and a group that took no part in the match, put nothing in, as in Go: a
replacement is written by a person, and a missing group is far more often a typing mistake than a request for the
text `$7`. A `$` before anything else stands for itself. A match of no width is replaced too, and the search moves
on by one code point, which is copied.

1. The text and the replacement, each only read, so each taken as a [string_view](../../core/aliases.md), the
   standard's view, and read where it lies: a [string](../../core/string/README.md) or a piece of one, a
   `std::string`, a literal, a `char*` or a `const char*`, each up to its NUL; a null pointer or an array without a
   NUL is no text there, as for `std::string_view`. A string or a slice passed costs no barrier at the call.
2. Every match replaced by what `f` gives for it, as Go's `ReplaceAllStringFunc` — but `f` is called with the
   [match](../match/README.md), its groups and its place, not only its text. What `f` returns, a
   [string](../../core/string/README.md), a `string_slice`, a `string_view`, a `std::string`, a literal or anything
   else a `string_view` is made of, is put in as it is: no `$` is read in it. `f` is called once a match, in order, a
   match of no width included. The text is a [slice](../../core/slice/README.md), a string or a piece of one (a
   literal, a `std::string` or a `std::string_view` is copied into a `string` by the caller, `string("…")`): no form
   of a string stands beside it, as one does beside [find](find.md), because the result is built text, not a piece of
   the argument; the matches `f` is given hold it with its object, nothing copied, and `f` may keep them. Takes part
   only when `f` is called with a `const match&` and gives something a `string_view` or a `string_slice` is made of.

- (1–2) Two forms of one name, the text a view in (1) and a slice in (2), whose matches hold it: the second
  argument tells them apart in every call, a text never being a function, so no call has two to choose from
  ([README: Text](../../core/README.md#text)).

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 |
| `with` | the replacement, with `$` references to the groups |
| `f` | the function of a match whose result is put in its place |

## Return value

A new string: the text between the matches as it was, each match replaced.

## Complexity

A search a match, as [all](all.md) walks them: linear in the length of the text times the length of the pattern
when each search stops at its match, quadratic in the length of the text at worst
([Complexity](README.md#complexity)); and linear in the length of the result; (2) a call of `f` a match.

## Exceptions

- `std::logic_error` on an empty regex (default-constructed).
- `length_error` when the result is longer than 4294967295 bytes, the most a [string](../../core/string/README.md)
  holds.
- (2) What `f` throws, which passes through; nothing is replaced then.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::regex date("(?<d>\\d{2})\\.(?<m>\\d{2})\\.(?<y>\\d{4})");
    println("{}", date.replace("od 01.10.2026 do 15.12.2026", "${y}-$2-$1"));
    println("{}", txt::regex("(\\w+)@").replace("jan@ i ola@", "$$$1 $9|"));
    println("{}", txt::regex("x*").replace("aż", "-"));
}
```

Output:

```text
od 2026-10-01 do 2026-12-15
$jan | i $ola |
-a-ż-
```

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>
#include <string>

using namespace sgcl;

int main() {
    txt::regex price("(\\d+)\\.(\\d{2}) PLN");
    println(price.replace(string("chleb 4.50 PLN, masło 12.99 PLN"), [](const txt::match& m) {
        int zloty = std::stoi(std::string(m[1].as_string_view()));
        int grosze = zloty * 100 + std::stoi(std::string(m[2].as_string_view()));
        return txt::format("{} gr", grosze);
    }));
    println(txt::regex("\\w+").replace(string("ala ma kota"),
                                       [](const txt::match& m) { return m.empty() ? "" : "*"; }));
}
```

Output:

```text
chleb 450 gr, masło 1299 gr
* * *
```

## See also

- [replace_first](replace_first.md): only the first match replaced
- [split](split.md): the pieces between the matches
- [sgcl::txt::regex](README.md)
