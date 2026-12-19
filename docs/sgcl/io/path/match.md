[sgcl](../../README.md) › [io](../README.md) › [path](README.md)

# sgcl::io::path::match

```cpp
expected<bool, error> match(string_view pattern_text, string_view name_text) noexcept;
```

Checks whether the whole name matches a shell pattern, Go's `filepath.Match`: without `**`, braces or hidden names,
which [io::glob_pattern](../glob_pattern/README.md) matches as Python's glob does. The pattern and the name are taken
element by element, so `*` and `?` never match a separator and the two must have as many elements:

| Pattern | Matches |
|---|---|
| `*` | any run of characters, the empty one included |
| `?` | one character |
| `[a-z0-9_]` | one character of the class: characters and ranges |
| `[^a-z]`, `[!a-z]` | one character outside the class |
| `\c` | the character `c` itself, inside a class as well |

Characters are UTF-8 code points, so `?` is one character however many bytes it takes and `[а-я]` is a range of
them; an invalid byte matches only the same byte. Go takes `^` alone for the negation; `!` is the shell's.

The pattern is checked whole before anything is matched: a malformed one is an error whatever the name.

## Parameters

| Parameter | Description |
|---|---|
| `pattern_text` | the pattern |
| `name_text` | the name to match |

## Return value

Whether the name matches, or an [error](../error/README.md) with `errc::invalid_pattern`, the operation `match` and the
pattern as its path, for a malformed pattern: a `[` never closed, a `\` at the end, a range whose end is below its
start, more than 64 `?` and classes in a part of an element between two `*`. A name longer than 64 KiB is not a path —
far above `PATH_MAX` on every system — and matches nothing: `false`, decided before anything of it is read (a
malformed pattern is still the error).

## Complexity

Linear in the lengths of the pattern and the name, times the `?` and classes of a part of an element between two `*`
(64 at most). An element is matched by going back to its last `*` at each mismatch while that stays within a few steps
for each character of the two, with nothing allocated; past that (a `*` before a long part that fails at its end),
the parts between the `*` are matched in place: the first at the name's start, the last at its end, each other one
where it first fits after the one before, its runs of literal characters looked for by a linear search and its
classes tested only where those agree. That allocates the name's characters, 4 bytes each, and the pattern's.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    const char* pairs[][2] = {{"*.cpp", "main.cpp"}, {"src/*.cpp", "src/a/b.cpp"},
                              {"[а-я]*", "яблоко"}, {"?", "я"}, {"[^a-c]x", "dx"},
                              {"\\*", "*"}, {"[z-a]", "b"}};
    for (auto [pattern, name] : pairs) {
        auto matched = io::path::match(pattern, name);
        string answer = matched ? to_string(*matched) : matched.error().message();
        println("{} {}: {}", pattern, name, answer);
    }
}
```

Output:

```text
*.cpp main.cpp: true
src/*.cpp src/a/b.cpp: false
[а-я]* яблоко: true
? я: true
[^a-c]x dx: true
\* *: true
[z-a] b: match [z-a]: invalid pattern
```

## See also

- [io::glob_pattern](../glob_pattern/README.md): `**`, braces and hidden names, as Python's glob
- [glob](glob.md): the paths of the file system that match a pattern
- [sgcl::io::path](README.md)
