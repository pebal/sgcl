[sgcl](../../README.md) › [io](../README.md)

# sgcl::io::line_editor

```cpp
#include <sgcl/io/line_editor.h>   // or <sgcl/io.h>

namespace sgcl::io {
    class line_editor;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::io::line_editor` reads a line from a terminal with the editing a shell gives it, Go's `golang.org/x/term`
`Terminal` and linenoise: what a REPL, an interactive client and an administration tool read their commands with. The
cursor moves by the arrows, Home and End and the Emacs keys (`^A` `^E` `^B` `^F`, Alt-B and Alt-F and Ctrl with the
arrows by words); characters are deleted and cut (Backspace, Delete, `^D`, `^K`, `^U`, `^W`, Alt-D, and `^Y` brings the
last cut back, `^T` swaps two); Up and Down (`^P`, `^N`) walk the history, the line being written kept below it; Tab
completes by a function of the program's ([line_editor_options](../line_editor_options.md)); `^L` clears the screen.
What is pasted is text, never keys: the editor asks the terminal for bracketed paste, and a line end inside a paste ends
a line, the rest waiting for the next read.

The text is UTF-8, a character's columns from a small table of the wide and the combining ones (East Asian Wide and
Fullwidth, the emoji: two; combining marks, the zero-width joiner, variation selectors: none) or from the program's
function (`txt::columns` has the whole of Unicode's tables), and a prompt's own colours are not counted. A line wider
than the terminal scrolls: the part in view is as many columns as the room (the terminal's columns less the prompt's
and one for the cursor) and at most four characters a column of it, so a run of characters of no width longer than four
a column is drawn in part, what follows it out of view until the cursor reaches it, the line read keeping all of it. On the program's own terminal (the default constructor)
the terminal is in raw mode for each read and given back after it; a standard input that is no terminal is read a line
at a time as it comes, without editing. Over two streams (an SSH channel, a pty's master) the bytes are the keys and the
screen as they are, the other end being the terminal, its width set by the program.

## Rules

- A handle of one word: the copies are the same editor, its history and its streams, `==` when they are. It is a
  [req::handle](../../core/req/handle.md), so an [atomic](../../core/atomic-handle/README.md) of it compares and swaps
  by identity; one made with nothing holds an editor of the program's terminal, as the default constructor makes it.
- One read at a time.
- What a terminal would act on is never written to it raw: a control character of the line, of a history entry or of a
  completion (a C0 or C1 control, DEL, a line or paragraph separator, a control of bidirectional text) is drawn as
  `\xHH` for each of its bytes, so that an entry holding ESC cannot set the title or the clipboard or repaint the
  screen; the line read keeps the character as it was. A tab of the line is drawn as a space, one in a completion's
  listing as `\x09`.
- A line has at most 65536 characters: a key, a paste, a yank or a completion that would make it longer is refused with
  a bell, the line unchanged, and [add_history](add_history.md) throws `std::invalid_argument` for a longer entry.
- A paste is held up to the bytes of the longest line (65536 characters); what comes past them is dropped with a bell,
  the bytes of something that looked like the paste's end and was not among them, so that a paste without an end does
  not grow the memory.

## How it works

The line is kept as its characters, and a key that changes it or moves the cursor draws it again: the prompt, then the
part in view. That part starts where it did at the key before, moved back to the cursor when the cursor went before
it, and forward, when the text up to the cursor no longer fits the view, to the first character from which it does,
found walking back from the cursor; that text, measured on the way, is drawn without being measured again, and after
the cursor the characters are drawn while they fit. A key's drawing measures (by the program's `width`, or the
library's table) and draws at most four characters a column of the room, whatever the line's length; the edit itself
costs at most the line's length and the text the key brings.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](line_editor.md) | the program's terminal, or a terminal over two streams |
| [read_line, async_read_line](read_line.md) | a line, edited |
| [history](history.md) | the lines read so far |
| [add_history](add_history.md) | a line added to the history |
| [clear_history](clear_history.md) | the history emptied |
| [set_columns](set_columns.md) | the width of the terminal at the other end of the streams |
| [columns](columns.md) | the width the next line is drawn in |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are of the same editor |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer keys("help\r" "x\x7f" "quit\x1b[D\x1b[D\x1b[D\x1b[Dq\x04\r");  // as a terminal sends them
    io::buffer screen;
    io::line_editor ed(keys, screen);
    while (auto line = ed.read_line("> ").value()) {
        println("[{}]", *line);
    }
    println("{}", ed.history().size());
}
```

Output:

```text
[help]
[quit]
2
```

## See also

- [line_editor_options](../line_editor_options.md): completion, the columns of a character, the history's size
- [make_raw](../make_raw.md): a terminal in raw mode, for keys read one by one
- [pty](../pty/README.md): a terminal for a child
