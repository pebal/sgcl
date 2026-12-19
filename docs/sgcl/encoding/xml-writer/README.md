[sgcl](../../README.md) › [encoding](../README.md) › [xml](../xml/README.md)

# sgcl::encoding::xml::writer

```cpp
#include <sgcl/encoding/xml.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class xml {
    public:
        class writer;
    };

    class xml::writer {
    public:
        using families = sgcl::families<encoding::family::token_writer>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::xml::writer` writes XML onto an [io::writer](../../io/writer/README.md) — Go's `xml.Encoder`
with `EncodeToken`: calls that make the document in order, each returning the writer so that they chain, gathered
in memory until [flush](flush.md) writes them out. For a whole [tree](../xml/README.md) there is
[node](node.md), or the tree's own [to_string](../xml/to_string.md) without a stream; for a value of a
program's type, [value](value.md).

A writer is a handle of one word: the text gathered, the stream, the elements open and the first mistake are a state
in managed memory, and a copy is the same writer, as a copy of an [io::file](../../io/file/README.md) is the same file.

## Rules

- **A mistake is kept, not thrown**: a name that is not a qualified name, an attribute after the content of an element
  began (or with no start tag), `end()` with no element open, the same attribute twice in a tag, a comment holding
  `--` or ending with `-`, an instruction named `xml` or holding `?>`, a carriage return in a comment or an
  instruction's data (a reader would make it a line feed, and no character reference exists there), `declaration()`
  after something was written, a value with no form in XML. The first one is kept — [last_error](last_error.md) has it
  whole, its code and its words, with no place, since it came from no input text — nothing after it is written, the
  open elements are let go of ([depth](depth.md) answers 0), and `flush()` gives it as an `io::error` of the
  `encoding` category, writing nothing of what was gathered since the last flush. The failure of the stream under it
  is kept too: `flush()` gives it again.
- **Escaping**: text is written with `&lt;`, `&amp;` and `&gt;`; an attribute's value (always in `"`) with
  `&quot;` too, and a tab, a line feed and a carriage return as character references, which a reader would
  otherwise make spaces. A carriage return in text is `&#xD;`, which a reader would otherwise make a line feed, and
  so is one in a CDATA section, written between two sections. A character XML cannot hold at all — a control, invalid
  UTF-8 — is written as U+FFFD, as Go writes it. So what the writer writes, a reader reads back as what was given.
- An element with no content is written `<empty/>`.
- **Indentation** ([style](../xml-style.md)`::indent`): each element on a line of its own, indented a level deeper
  than its parent — but inside an element that holds text, from the text on, whose content is written as it is.
  `style::declaration` writes `<?xml version="1.0" encoding="UTF-8"?>` first.
- **Namespaces** are the program's: the writer makes no declarations of its own, and `xmlns` and `xmlns:p` are
  attributes like any other.
- The writer does not check that the document has one root: it writes fragments too (the stanzas of a stream that
  never ends, as XMPP writes).
- `flush()` writes on the thread that calls it; `async_flush()` in a task gives the worker back while the stream
  waits. What was gathered is written in one write, so `flush()` is called between the parts of a large document.
  A writer no handle holds any more writes nothing: the collector frees what it gathered. The task holds the
  writer's state, never the handle: on a thread, `w.async_flush().wait()` is right wherever `w` lies, its own
  stack included.
- **A handle of one word.** A copy is the same writer — one text gathered, one stream, the elements open, one
  mistake — so what one writes goes into the text every copy flushes, and a move is a copy: a writer moved from is
  the same writer ([operator==](operator_cmp.md) says whether two are one). One thread or task writes at a time,
  through any of its copies. A writer made by its default constructor is empty (`!w`): `operator bool` and `==` work
  on it, and every other operation throws `std::logic_error` at the call, `async_flush` before its task is made.

### From code written for Go

| With Go | With sgcl::encoding |
|---|---|
| `xml.NewEncoder(w)`, `EncodeToken` | `xml::writer(out)`, `start`, `attribute`, `text`, `end`…: a mistake kept and given by `flush()` |
| `Encoder.Indent(prefix, indent)` | `style{indent}`: no prefix; text content left as it is |
| `Encoder.Flush`, `Close` | `flush()`, `async_flush()`: the stream stays open |
| `xml.EscapeText` | what `text` and `attribute` do; Go escapes `"` and `'` in text too |
| `Encoder.Encode(v)`, `EncodeElement(v, start)` of a structure | `value("name", v)`; `node(x)` of a tree |

## How it works

Making a writer is one managed allocation, its state. A write appends to the text inside the state at the call: the
handle's one word reaches the state, and its test for an empty handle is one comparison of that word with null, on the
word the write loads anyway, and the append is inline in the program. The text is plain memory the state holds, which
the collector counts when it decides to start a cycle, as it counts its managed pages: a block of its own, made at the
first write, which a write that outgrows it grows to twice the size, in place where the system can
([to_string](../xml/to_string.md) writes into blocks the thread lends instead, which nothing counts). Beside the text
the writer keeps its open elements, 32 bytes and the name of each (the first 8 elements and 64 characters of names
inside the state), the open tag's attribute names after them and, in a tag of more than 16 attributes, an index of them,
about 50 bytes an attribute of a name of 13 characters with the blocks' room (51 200 bytes for a tag of attribute_0 to
attribute_999) — all in counted plain memory too: a writer keeps no memory the collector does not count. A block the
writer lets go of — the room past 8 KiB at a flush — is freed at once. A [flush](flush.md) that writes keeps the room of
the text for the writes that follow when it is 8 KiB or less, and gives all of it back when it is more; the blocks of
the open elements, of their names and of the attributes keep their room when it is 16 KiB or less, or twice what is
still open, and are made again in the size of what is open, or of 8 KiB, when they are larger, so the room of a deep or
wide part is given back once the part is closed and flushed. After a flush a writer keeps at most 8 KiB of text room it
does not use: 4 000 writers of 40 KB each, let go of after their flush, peaked at 7.9 MB of memory. A writer whose
stream failed writes nothing more and gives the text, the open elements, their names and the attributes back at once
([depth](depth.md) answers 0 from then on); a mistake gives the open elements, their names and the attributes back as
well (depth 0). What a writer has
gathered and not flushed it keeps whole until the sweep, counted, as a json
[writer](../json-writer/README.md#how-it-works) does: 400 writers of 1 MB each, let go of unflushed, peaked at 10 to 17
MB; 400 writers of 1 000 elements open with names of 4 000 characters, let go of after flushing as they wrote, at 21 to
23 MB, and 400 of one tag of 10 000 attributes at 16 to 17 MB. The state no handle holds is freed in the collector's
sweep, on the collector's thread, and nothing flushes it.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](xml-writer.md) | an empty writer, a writer onto a stream in a style, or a copy that shares one |
| `(destructor)` | drops the handle; the state is left to the collector, what was not flushed with it |
| [operator=](operator_assign.md) | the handle of another writer: both share its state |

#### Writing

| Function | Description |
|---|---|
| [declaration](declaration.md) | the XML declaration, first |
| [start](start.md) | the start tag of an element |
| [attribute](attribute.md) | an attribute of the element just started |
| [text](text.md) | text, escaped |
| [cdata](cdata.md) | a CDATA section |
| [comment](comment.md) | a comment |
| [instruction](instruction.md) | a processing instruction |
| [end](end.md) | the end of the element started last |
| [node](node.md) | a node of a tree, whole |
| [value](value.md) | a value of a program's type as an element |
| [flush, async_flush](flush.md) | writes what was gathered onto the stream |

#### Observers

| Function | Description |
|---|---|
| [last_error](last_error.md) | the first mistake |
| [depth](depth.md) | the elements open |
| [operator bool](operator_bool.md) | whether the handle holds a writer |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles are one writer |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::xml::writer w(io::stdout, encoding::xml::style{2, true});
    w.start("svg").attribute("xmlns", "http://www.w3.org/2000/svg").attribute("width", "40");
    for (int i : range(2)) {
        w.start("circle").attribute("r", to_string(5 + 5 * i)).end();
    }
    w.start("text").text("5 < 10 & \"quoted\"").end();
    w.comment(" made by hand ");
    w.node(encoding::xml("desc", "a tree, whole"));
    w.end();
    if (auto r = w.flush(); !r) {
        return 1;
    }

    encoding::xml::writer bad(io::stdout);
    bad.start("a").text("t").attribute("late", "1");
    println("\n{}", bad.last_error()->message());
}
```

Output:

```text
<?xml version="1.0" encoding="UTF-8"?>
<svg xmlns="http://www.w3.org/2000/svg" width="40">
  <circle r="5"/>
  <circle r="10"/>
  <text>5 &lt; 10 &amp; "quoted"</text>
  <!-- made by hand -->
  <desc>a tree, whole</desc>
</svg>
an attribute with no start tag open to hold it
```

## See also

- [reader](../xml-reader/README.md): XML a token at a time
- [xml](../xml/README.md): the tree, and its `to_string`
- [style](../xml-style.md); [error](../error/README.md)
- [family::token_writer](../family/token_writer.md): the family it declares
- [sgcl::encoding::xml](../xml/README.md)
