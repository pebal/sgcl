[sgcl](../../README.md) › [encoding](../README.md) › [xml](../xml/README.md)

# sgcl::encoding::xml::reader

```cpp
#include <sgcl/encoding/xml.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class xml {
    public:
        class reader;
    };

    class xml::reader {
    public:
        using families = sgcl::families<encoding::family::token_reader>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::xml::reader` reads XML a token at a time — Go's `xml.Decoder` — over a document in memory or a
stream that brings it a piece at a time. [next](next.md) gives the next [token](../xml-token/README.md),
[peek](peek.md) the one `next()` will give, [read](read.md) the next node whole (an element
with everything inside it, as a [tree](../xml/README.md), or as a value of a program's type), [skip](skip.md)
passes over it. Nothing of the document is held but the token being read, so a feed of a million entries is read
in the memory of one: peek at each start, read the entries wanted, step over the rest.

Everything the [tree](../xml/README.md#rules) says of what is well formed holds here: no DTD, the five entities, the limits
of [options](../xml-options.md) (`max_depth`, `max_token_size`), namespaces, the encodings, the errors with their
place.

A reader is a handle of one word: its position, its buffer, the token peeked and its error are a state in managed
memory, and a copy is the same reader, as a copy of an [io::file](../../io/file/README.md) is the same file.

## Rules

- **Errors are a state, not a result per call**: `next()` gives `nullopt` at the end of the document and on an
  error, which [last_error](last_error.md) then keeps — a loop reads as a loop, as with
  `buffered_reader::lines()`. After an error every call gives `nullopt` (`false` from `skip()`). The error has the
  byte of the input, the line, the column in characters and the path of the elements open (`"/feed/entry"`).
- **`read()` and `skip()` take the next node**: an element whole, a text (the pieces of one text joined), and the
  comments and instructions a tree keeps. They leave out what a tree leaves out — comments without
  `options::keep_comments`, white space alone between elements without `options::keep_whitespace` — and the XML and
  DOCTYPE declarations. At the end tag of the element they are inside they give `nullopt` and `false` and leave the
  end tag for `next()`, so that `while (auto child = r.read())` goes over the children of the element whose start
  was the last token.
- **A stream** is read into a buffer of the reader's own, which grows to hold a token and no more (up to
  `options::max_token_size`); after a token past 64 KB, once what is left unread fits a block again, the buffer and
  the room the token's text was decoded in go back to one block of 8 KB, so a reader does not hold its largest token
  to its end. A token that arrives a byte at a time is followed by a finder that looks at each new
  byte once for where the token ends, and is read once that end is there: a reader of a slow stream does not read
  a large token again with every byte that comes, which would be quadratic. The stream failing ends the reading
  after the tokens it brought: `last_error()` has `errc::io` and the stream's own error in `io_error()`.
- **On a thread and in a task**: `next()`, `peek()`, `read()` and `skip()` read the stream on the thread that
  calls them; `async_next()`, `async_peek()`, `async_read()` and `async_skip()` give the worker back while the
  stream waits. A document in memory never waits. The task holds the reader's state, never the handle: on a
  thread, `r.async_next().wait()` is right wherever `r` lies, its own stack included, and a task goes on to its end
  when the handle is gone.
- **`read<T>()`** gives the next element as a value of a program's type, mapped as
  [A program's types](../xml/README.md#a-programs-types) says. An element that is not a `T` — or text where an element was
  expected — stops the reader, and `last_error()` has the path inside the element and the offset of its start. A
  document of any length is read a value at a time in the memory of one element.
- [offset](offset.md) is the byte of the input where the next token starts;
  [depth](depth.md) the elements open around it.
- **A handle of one word.** A copy is the same reader — one position, one token peeked, one error — so a read
  through one advances every copy, and a move is a copy: a reader moved from is the same reader
  ([operator==](operator_cmp.md) says whether two are one). One thread or task reads it at a time, through any of
  its copies. A reader made by its default constructor is empty (`!r`): `operator bool` and `==` work on it, and
  every other operation throws `std::logic_error` at the call, an `async_` form before its task is made. The state
  no handle holds is the collector's, and the rest of the document is not read.

### From code written for Go

| With Go | With sgcl::encoding |
|---|---|
| `xml.NewDecoder(r)`, `Token()` | `xml::reader(in)`, `next()`: `nullopt` and `last_error()` in place of `(nil, err)`; `async_next()` in a task. Always strict, no DTD, UTF-16 and the single byte encodings built in |
| `Decoder.DecodeElement(&v, &start)` | `peek()` then `read<T>()`, or `read()` for a tree |
| `Decoder.Skip()` | `skip()`: the next node, not the rest of the current element |
| `Decoder.InputOffset`, `InputPos` | `offset()`; the error's `line()`, `column()` |
| `Decoder.RawToken` | none: names are always resolved; the prefix stays in the token's `name()` |

## How it works

Making a reader is one managed allocation, its state of 944 bytes. Every operation reaches the state through the
handle's one word, and its test for an empty handle is one comparison of that word with null, on the word the call
loads anyway. Measured on a small document read token by token (about 3 µs), the making costs the thread that
reads about 15 ns, and the collector's thread under 0.3 µs. [xml::parse](../xml/parse.md) of a text or a stream
keeps the same state on its own stack, not in managed memory.

A reader of a document in memory reads it where it lies. A reader of a stream refills its buffer, a managed one of its
own, when a token goes on past what the buffer holds: by the stream's `read` on the thread that calls a method, into
the room left in the buffer, or by its `async_read` in an `async_` form, given that room with the buffer as its owner.
Over a source that has `async_read` alone, directly or through one of io's wrappers, whose `read` would go through
io's [bounce](../../io/reader/read.md#how-it-works), a refill is that `async_read` on the reader's own buffer, run as
a task on the [scheduler](../../async/scheduler/README.md)'s workers and waited for on the calling thread: no block of
the bounce a read, only the task's frames (the library's and the source's own `async_read`'s), left to the collector,
and the switch to a pool thread and back. A long token costs what it costs over a synchronous stream: the buffer grows
to hold it, as the rules above say, and each refill reads into the room left.

What the reading works in, the state holds, and the collector counts all of it when it decides to start a cycle. The
buffer of a stream and the block a document in another encoding is read into before it becomes UTF-8 (8 KB) are managed
memory; the room a token's text is decoded in and 8 bytes an attribute of its largest tag are plain memory the collector
counts as it counts its managed pages, grown in place where the system can, and given back where the reader's work ends,
at the end of the document and at an error, a `read<T>` whose element is no T among them. A reader let go of before its end keeps what it holds until the sweep: its
state of 944 bytes, its buffer and the room of the text, up to 64 KB each, or what a longer token made them until the
next read of the stream gives that back, and the attributes' places. Counted, it starts the next cycle sooner: 400
readers of a comment of 1 MB, let go of after it, peaked at 28 to 32 MB. The state and its buffers are freed in the
sweep, on the collector's thread.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](xml-reader.md) | an empty reader, a reader of a text or of a stream, or a copy that shares one |
| `(destructor)` | drops the handle; the state, its buffer and strings are left to the collector |
| [operator=](operator_assign.md) | the handle of another reader: both share its state |

#### Reading

| Function | Description |
|---|---|
| [next, async_next](next.md) | the next token |
| [peek, async_peek](peek.md) | the token `next()` gives next, left where it is |
| [read, async_read](read.md) | the next node whole, or the next element as a value of a program's type |
| [skip, async_skip](skip.md) | passes over the node `read()` would give |

#### Observers

| Function | Description |
|---|---|
| [last_error](last_error.md) | what stopped the reader |
| [offset](offset.md) | the byte of the input where the next token starts |
| [depth](depth.md) | the elements open around the next token |
| [operator bool](operator_bool.md) | whether the handle holds a reader |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles are one reader |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string feed = R"(<?xml version="1.0" encoding="UTF-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <title>News</title>
  <entry><id>1</id><title>First</title></entry>
  <!-- an entry was here -->
  <entry><id>2</id><title>Second</title></entry>
</feed>)";

    // every token
    encoding::xml::reader tokens(feed);
    while (auto t = tokens.next()) {
        if (t->type() == encoding::xml::token::kind::start_element) {
            println("{}<{}> in {}", string(tokens.depth(), ' '), t->local_name(),
                    t->namespace_uri());
        }
    }

    // the entries whole, the rest stepped over
    encoding::xml::reader r(feed);
    while (auto t = r.peek()) {
        if (t->is_start("{http://www.w3.org/2005/Atom}entry")) {
            encoding::xml entry = r.read().value();
            println("{}: {}", entry.child("id").text(), entry.child("title").text());
        } else {
            r.next();
        }
    }

    encoding::xml::reader bad("<feed>\n  <entry>&nbsp;</entry>\n</feed>");
    while (bad.next()) {
    }
    println(bad.last_error()->message());
}
```

Output:

```text
 <feed> in http://www.w3.org/2005/Atom
  <title> in http://www.w3.org/2005/Atom
  <entry> in http://www.w3.org/2005/Atom
   <id> in http://www.w3.org/2005/Atom
   <title> in http://www.w3.org/2005/Atom
  <entry> in http://www.w3.org/2005/Atom
   <id> in http://www.w3.org/2005/Atom
   <title> in http://www.w3.org/2005/Atom
1: First
2: Second
2:10 /feed/entry: undefined entity &nbsp; (only the five of XML are known: no DTD is read)
```

## See also

- [token](../xml-token/README.md): what `next()` gives
- [xml](../xml/README.md): the tree, and `parse` of a whole document
- [writer](../xml-writer/README.md): XML onto a stream
- [error](../error/README.md); [buffered_reader](../../io/buffered_reader/README.md)
- [family::token_reader](../family/token_reader.md): the family it declares
- [sgcl::encoding::xml](../xml/README.md)
