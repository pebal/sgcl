[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::diff_chars

```cpp
#include <sgcl/txt/diff.h>   // or <sgcl/txt.h>

vector<diff_edit> diff_chars(string_view a, string_view b, const diff_options& o = {});
```

Returns the edit script that turns `a` into `b` by code points: a code point of UTF-8 is never split (a byte that is
not UTF-8 is a unit of its own).

## Parameters

| Parameter | Description |
|---|---|
| `a` | the old text |
| `b` | the new text |
| `o` | the [diff_options](diff_options.md): the algorithm, whether white space counts |

## Return value

The edit script: runs of code points equal, removed from `a` and inserted from `b`, in the order of the texts, as
byte ranges of both; empty when both texts are empty.

## Complexity

O((N + M) · D) for Myers, N and M the units of the two texts and D the units changed, after the units both share at the
front and the back are set aside; in linear space. Past `max_cost` edits in one part of the texts
([diff_options](diff_options.md)) the search of that part is cut, git's bound by default. A call's searches have a work
budget together: 64 a byte of the two texts and 2^20, whatever the unit, the work being the diagonals the searches step
on and the units their paths pass, every part counted together; a diff of lines or words, few units of many bytes, gets
the room its bytes pay for. Past it every part left is cut at its first step, so the call is linear in the bytes of its
texts and the script it returns is still valid — every unit of both texts in order, removed, inserted or equal — but no
longer the shortest. Where it is reached is a measurement, not a promise: by lines, texts of 20 to 60-byte lines with
10 % or 20 % of 104 000 lines replaced, 40 % of 26 000, or a mebibyte with 1 % of its code points changed take 3 to 6 % of
it and get the shortest script; two unrelated texts of a megabyte by code points reach it. With `max_cost` `SIZE_MAX`
there is no budget: the search goes to the end, always the shortest script, in O((N + M) · D). Patience adds a sort of
the unique units, O(U log U), and its searches share the call's budget. The memory is 9 bytes a code point of the two
texts (where it starts, its number, whether it changed) and the search's own arrays, sized by the cost and not by the
texts: a code point is its own number, with no table of the distinct ones.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

void show(const string& a, const string& b, const vector<txt::diff_edit>& edits) {
    for (const auto& e : edits) {
        if (e.kind == txt::diff_kind::equal) {
            print("[{}]", a.substr(e.old_begin, e.old_end - e.old_begin));
        } else if (e.kind == txt::diff_kind::remove) {
            print("[-{}]", a.substr(e.old_begin, e.old_end - e.old_begin));
        } else {
            print("[+{}]", b.substr(e.new_begin, e.new_end - e.new_begin));
        }
    }
    println("");
}

int main() {
    string a = "kąt", b = "kot";
    show(a, b, txt::diff_chars(a, b));
}
```

Output:

```text
[k][-ą][+o][t]
```

## See also

- [diff_words](diff_words.md)
- [diff_lines](diff_lines.md)
- [diff_edit](diff_edit.md)
- [sgcl::txt](README.md)
