[sgcl](../../README.md) › [encoding](../README.md) › [email](README.md)

# sgcl::encoding::email::parse

```cpp
static expected<email, error> parse(string_view text);                          // (1)
static expected<email, error> parse(string_view text, const limits& l);         // (2)
static expected<email, error> parse(span<const byte> data);                     // (3)
static expected<email, error> parse(span<const byte> data, const limits& l);    // (4)
static expected<email, error> parse(const io::reader& in);                      // (5)
static expected<email, error> parse(const io::reader& in, const limits& l);     // (6)
```

A message read as the readers of mail read one: the head's fields (folded lines, the obsolete syntax, UTF-8),
the line that is not a field taken as the start of the body, an mbox's "From " line before the head skipped, the
MIME tree (multiparts by their boundaries, nested, a multipart/digest's parts as messages, a message/rfc822 part
read as a message of its own), each leaf's transfer encoding undone. LF alone is taken for CRLF. The nesting is
read by a stack of the parse's own, not a call a level: `max_depth` raised for a message nested deep costs memory,
a level's boundary and place, never the thread's stack, and no more time than its text.

- (1–2) A text, read where it lies, given as a [string_view](../../core/aliases.md), which every text converts to: a
  string or a piece of one, a `std::string`, a literal, a `char*` or a `const char*` up to its NUL; (3–4) bytes, which
  a text never reaches, nor bytes (1–2); (5–6) all of a reader, at most `max_size` + 1 bytes of it: past `max_size`
  the reading stops before the rest is read or held. Over a reader that has `async_read` alone, directly or through
  one of io's wrappers, the reading is a task run once and waited for: its reads go into one block made for the whole
  read, with no block of io's [bounce](../../io/reader/read.md#how-it-works) a read.
- (1, 3, 5) Within the default [limits](../email-limits.md); (2, 4, 6) within `l`.

## How it works

The lines of the message that start with `--` are found in one pass over it, at its first multipart, and filed once
each, 16 bytes a line, under a key: the line's text after the `--`, without the spaces, tabs and CRs at its end. A
multipart's next delimiter is then a lookup of its boundary's key among them, each line found checked as a delimiter
of that boundary (the boundary whole, then white space and the line's end), never a search of its part, which holds
every multipart nested in it.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the message |
| `data` | its bytes |
| `in` | where it is read from, to its end |
| `l` | the limits |

## Return value

The message, or the [error](../error/README.md): `errc::limit_exceeded` for a head past `max_header_bytes`, a part
past `max_parts` or (5–6) a reader's text past `max_size` (without a place), `errc::depth_limit` for nesting past
`max_depth`, `errc::io` for a reader that failed. Nothing else is refused: a malformed part is read as well as it
can be.

## Complexity

Linear in the size of the message, and the lines that start with `--` sorted once: O(n log n), at any nesting
`max_depth` lets through. Boundaries that RFC 2046 does not allow cost more: one that differs from another nested in
its part only in the spaces, tabs or CRs at its end, or one that holds a line break, has the other's lines read again
at each level of such nesting: O(n · `max_depth`) at worst.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;


int main() {
    string text = "From: John Doe <jdoe@machine.example>\nSubject: Hello\n\nThis is a message.\n";
    auto m = encoding::email::parse(text);
    println("{} | {} | {}", m->from()->name(), m->subject(), m->text());

    encoding::email::limits small;
    small.max_header_bytes = 16;
    auto refused = encoding::email::parse("Subject: a long subject line\r\n\r\n", small);
    println("{}", refused.error().message());
}
```

Output:

```text
John Doe | Hello | This is a message.

offset 0: header block too large
```

## See also

- [load, async_load](load.md)
- [limits](../email-limits.md)
- [email](README.md)
