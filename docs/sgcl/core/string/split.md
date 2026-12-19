[sgcl](../../README.md) › [core](../README.md) › [string](README.md)

# sgcl::string::split

```cpp
pieces split(const basic_string& sep, size_type max_parts = 0) const noexcept;    // (1)
template<size_t N>
pieces split(const CharT (&sep)[N], size_type max_parts = 0) const;               // (2)
pieces split(CharT sep, size_type max_parts = 0) const noexcept;                  // (3)
pieces split(char32_t sep, size_type max_parts = 0) const noexcept                // (4)
    requires (!std::same_as<CharT, char32_t>);
pieces split(int, size_type = 0) const = delete;                                  // (5)
pieces split(std::nullptr_t, size_type = 0) const = delete;                       // (6)
```

Splits the string at the occurrences of `sep`: the pieces between them, in order, as a range of slices into the
string, [pieces](../string-pieces/README.md).

1. Splits at a text, kept by the range as a string, as a function that keeps text takes it, `const basic_string&`:
   a string's own object, one word and nothing copied; a slice of the whole of a string the same object; a piece, a
   `std::string`, a `const CharT*` (up to its NUL) or another member of [family::text](../family/text.md) (a class of
   the program's) a string made once at the call, by its implicit constructor; a `std::string_view` only as
   `string(sv)`, the copy spelled at the call ([constructor](string.md)).
2. Splits at the characters of an array, a literal, read up to its first NUL or its end, whichever comes first,
   never past it, and kept inside the range when they are at most 16 bytes, with no string made; past that in a
   string made once at the call.
3. Splits at a character.
4. Splits at a code point, at its units: the bytes of its UTF-8 in a `string` and a `u8string`, `split(U'·')`, one
   unit or a surrogate pair in a `u16string`. A value that is no code point (a surrogate, past U+10FFFF) occurs
   nowhere, not as the U+FFFD it would be written as: the string is one piece. For every string but a `u32string`,
   whose (3) takes a code point.
5. Deleted. `'ż'` in a UTF-8 source is, where a compiler takes it, a multi-character literal of type `int`, two bytes in
   one value, which a `char` separator would cut to its last byte, so `split('ż')` does not compile; `split(U'ż')` is
   (4).
6. Deleted: `split(nullptr)` does not compile, which would otherwise reach (1) through a null `const CharT*` and be
   read as a C string; `split(0)` is refused by (5).

An empty piece stands where two separators meet and where a separator begins or ends the string: Go's
`strings.Split` keeps them all, Java's `split` drops the empty pieces at the end. An empty piece is the empty slice,
without an owner: it keeps nothing alive. A string in which `sep` does not
occur is one piece, the whole string. An empty `sep` splits into the code points one by one, as Go's
`strings.Split(s, "")` does: in UTF-8 a piece is the bytes of one code point (an invalid byte a piece of its own),
in UTF-16 a unit or a surrogate pair. An empty string splits
into nothing, where Go's `strings.Split` gives one empty piece. With `max_parts`, there are at most that many
pieces, and the last holds the rest of the string, separators and all; 0 is no limit.

Nothing is searched by the call: each piece is found as the walk reaches it, one search per piece, and nothing is
allocated. Each piece with characters is a [slice](../slice/README.md) that holds the string's object, valid on its own
wherever it is kept. The separator is kept by the range, so a temporary separator in the head of a range-for cannot
dangle: a text (1) as a string — the separator's own object when it is a string or the whole of one, at any length,
a string made at the call of its characters otherwise — and an array (2) inline when it is at most 16 bytes, in a
string of its own past that.

## Parameters

| Parameter | Description |
|---|---|
| `sep` | the separator: a text, a character or a code point |
| `max_parts` | the most pieces to give, the last holding the rest of the string; 0, the default, is no limit |

## Return value

The range of the pieces, a [pieces](../string-pieces/README.md) holding this string, the separator and the limit; its
elements are `string_slice`s, `slice<const CharT>`.

## Complexity

- (1) Constant: the string's word kept. A separator that is not a string is made one at the call, linear in its
  characters (none for a slice of the whole of a string).
- (2) Constant for a separator of at most 16 bytes; linear in it past that, a copy into a string.
- (3–4) Constant.

The walk of the range is linear in the length of the string, one search for the separator per piece.

## Exceptions

- (1), (3–4) None. A separator made a string at the call throws there, before the call: what the member's
  `as_string()` throws for a class of the program's; nothing for a string, a text slice, a `std::string` or a
  pointer.
- (2) `length_error` when a separator longer than 16 bytes, copied into a string of its own, would pass
  `max_size()`, which no array reaches.

## Notes

The code points of a text are walked without pieces by [runes](../runes/README.md), as `char32_t`s.

The pieces are kept as they are by a container of slices, `vector<string_slice> parts(from_range, s.split(','))`,
or as strings of their own by a container of strings, `vector<string> parts(from_range, s.split(','))`: every
sequence of the library has a constructor from a range, its one spelling with `from_range`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <string>

using namespace sgcl;

int main() {
    string csv = "a,b,,c,";
    for (string_slice piece : csv.split(',')) {
        print("[{}]", piece);
    }
    println("");

    for (string_slice piece : csv.split(',', 2)) {
        print("[{}]", piece);
    }
    println("");

    vector<string> parts(from_range, string("usr::local::bin").split("::"));
    std::string sep = "/";
    vector<string_slice> dirs(from_range, string("usr/local/bin").split(sep));
    string dash = "-";
    // the string's object kept as the separator
    vector<string_slice> date(from_range, string("2026-10-25").split(dash));
    println("{} {} {} {}", parts.size(), parts[2], dirs[1], date[0]);

    vector<string> dots(from_range, string("a·b·c").split(U'·'));
    vector<string> letters(from_range, string("żółw").split(""));  // a code point a piece
    println("{} {} {}", dots.size(), letters.size(), letters[1]);

    vector<string_slice> fields(from_range, csv.split(','));
    println("{} {}", fields[2].empty(), fields[2].owner() == nullptr);

    println("{} {}", string().split(',').empty(), csv.split(';').empty());
}
```

Output:

```text
[a][b][][c][]
[a][b,,c,]
3 bin local 2026
3 4 ó
true true
true false
```

## See also

- [fields](fields.md): the words between runs of white space
- [join](join.md): one string of the pieces with a separator between each two
- [pieces](../string-pieces/README.md): the range `split` returns
- [slice](../slice/README.md): what a piece is
- [sgcl::string](README.md)
