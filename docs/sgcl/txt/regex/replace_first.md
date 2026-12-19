[sgcl](../../README.md) › [txt](../README.md) › [regex](README.md)

# sgcl::txt::regex::replace_first

```cpp
string replace_first(string_view text, string_view with) const;    // (1)
template<class F>
string replace_first(const string_slice& text, F&& f) const;       // (2)
```

Returns the text with the first match of the pattern replaced and the rest as it was. The replacement is read as
[replace](replace.md) reads it: `$1`, `${1}` and `${name}` for a group, `$0` for the whole match, `$$` for a
dollar, and nothing for a group the pattern does not have or that took no part.

1. The text and the replacement, each only read, so each taken as a [string_view](../../core/aliases.md), the
   standard's view, and read where it lies: a [string](../../core/string/README.md) or a piece of one, a
   `std::string`, a literal, a `char*` or a `const char*`, each up to its NUL; a null pointer or an array without a
   NUL is no text there, as for `std::string_view`. A string or a slice passed costs no barrier at the call.
2. The first match replaced by what `f` gives for it, as [replace](replace.md)'s (2): `f` is called with the
   [match](../match/README.md) and what it returns is put in as it is. The match holds the text as (2) of `replace`
   says, with its object, nothing copied, and the text is a slice alone for the reason given there. Takes part only
   when `f` is called with a `const match&` and gives something a `string_view` or a `string_slice` is made of.

- (1–2) Two forms of one name, the text a view in (1) and a slice in (2), whose matches hold it: the second
  argument tells them apart in every call, a text never being a function, so no call has two to choose from
  ([README: Text](../../core/README.md#text)).

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 |
| `with` | the replacement, with `$` references to the groups |
| `f` | the function of the match whose result is put in its place |

## Return value

A new string: the text with its first match replaced, or a copy of the text when there is no match.

## Complexity

Linear in the length of the text times the length of the pattern.

## Exceptions

- `std::logic_error` on an empty regex (default-constructed).
- `length_error` when the result is longer than 4294967295 bytes, the most a [string](../../core/string/README.md)
  holds.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::regex first_word("^(\\w)(\\w*)");
    println("{}", first_word.replace_first("łódź i kraków", "[$1]$2"));
    println("{}", txt::regex("a").replace_first("banana", "A"));
}
```

Output:

```text
[ł]ódź i kraków
bAnana
```

## See also

- [replace](replace.md): every match replaced
- [sgcl::txt::regex](README.md)
