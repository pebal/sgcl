[sgcl](../README.md) › [io](README.md)

# sgcl::io::line_editor_options

```cpp
#include <sgcl/io/line_editor.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct line_editor_options {
        function<vector<string>(string_view line, size_t cursor)> complete;
        function<int(char32_t)> width;
        size_t history_size = 1000;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

How a [line_editor](line_editor/README.md) completes, measures and remembers. `complete` is given the line and the
cursor's place in it, a byte of its UTF-8 (the text before the cursor is `line.substr(0, cursor)`), and gives the lines
that may complete the text before the cursor, whole: one replaces that text, several put their common beginning and,
at a second Tab, are listed under the line. A text that would make the line longer than 65536 characters is refused with
a bell, the line unchanged, as a key past that limit is. The line is a [string_view](../core/aliases.md) of the UTF-8
the editor keeps, valid for the call only: `string(line)` keeps it. `width` gives a character's columns (0, 1 or 2),
for a table larger than the library's own small one: `txt::columns`, which is above io.

## How it works

While `complete` is set, the editor keeps the line in UTF-8 beside the characters it edits, and changes it with them at
every key: a character typed, deleted or cut, a paste, a yank, a history entry recalled, a completion taken. An edit
moves the UTF-8 after the cursor once, as it moves the characters, so it costs what the edit costs already, and the
buffer grows by doubling, up to 4 bytes a character. A Tab hands `complete` a view of that buffer and the cursor's
byte, which the editor keeps as the cursor moves: no copy and no allocation of the editor's, whatever the line's length;
what the function allocates for its answer is its own. Without `complete` no UTF-8 is kept and a Tab does nothing.

## Member objects

| Field | Description |
|---|---|
| `complete` | the completions of the text before the cursor, given a view of the line and the cursor's byte in it; none by default, a Tab is nothing |
| `width` | the columns of a character; the library's table when empty |
| `history_size` | the lines the history keeps; 1000 by default |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::line_editor_options o;
    o.complete = [](string_view line, size_t cursor) {
        vector<string> found;
        for (const char* word : {"connect", "close", "quit"}) {
            if (std::string_view(word).starts_with(line.substr(0, cursor))) {
                found.push_back(word);
            }
        }
        return found;
    };
    io::buffer keys("q\t\r" "co\t\r");
    io::buffer screen;
    io::line_editor ed(keys, screen, 80, o);
    println("{}", *ed.read_line().value());
    println("{}", *ed.read_line().value());
}
```

Output:

```text
quit
connect
```

## See also

- [line_editor](line_editor/README.md)
