[sgcl](../../README.md) › [encoding](../README.md) › [json](../json/README.md)

# sgcl::encoding::json::reader

```cpp
#include <sgcl/encoding/json.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class json {
    public:
        class reader;
    };

    class json::reader {
    public:
        using families = sgcl::families<encoding::family::token_reader>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::json::reader` reads JSON piece by piece, from a text in memory or from a stream a block at a
time: the [tokens](../json-token/README.md) one after another ([next](next.md)), whether the array or the object
open has another element ([more](more.md)), the next value whole as a [json](../json/README.md) or as a type of
the program ([read](read.md)), the next value checked and passed over ([skip](skip.md)).
It is what Go's `json.Decoder` and v2's `jsontext.Decoder` are: for an input that is not wanted in memory whole —
a log of values one after another (NDJSON), an array of a million records read a record at a time — and for a
loader that wants to know where each piece of its input was. `std` has no JSON.

The reader keeps the first error and stops there: a method returns `nullopt` (or `false`) at the end of the input
and at an error alike, and [last_error](last_error.md) tells the two apart and says what went wrong
and where. [json::parse](../json/parse.md) of a stream reads as a reader does, one value, and checks that nothing
follows it.

A reader is a handle of one word: its position, its block and its error are a state in managed memory, and a copy
is the same reader, as a copy of an [io::file](../../io/file/README.md) is the same file.

## Rules

- **A handle of one word.** A copy is the same reader — one position, one block, one error — so a read through one
  advances every copy, and a move is a copy: a reader moved from is the same reader
  ([operator==](operator_cmp.md) says whether two are one). One thread or task reads it at a time, through any of
  its copies. A reader made by its default constructor is empty (`!r`): `operator bool` and `==` work on it, and
  every other operation throws `std::logic_error` at the call, an `async_` form before its task is made.
- **Every method reads on the thread that calls it**, and has a form for a task with `async_` in front:
  `r.next()`, `co_await r.async_next()`. A reader of a text in memory never waits. The task holds the reader's
  state, never the handle: on a thread, `r.async_next().wait()` is right wherever `r` lies, its own stack
  included, and a task goes on to its end when the handle is gone.
- **The first error stops it.** The error has the offset in the input, the line and the column (in code points),
  counted across the blocks already let go: the lines of a block are counted when the reader lets the block go,
  so a text read without an error counts nothing it does not have to. Every call after an error returns
  `nullopt` or `false`.
- **The grammar is RFC 8259's, and the defaults are Go's v2**: invalid UTF-8 and a lone surrogate (`\ud800`
  alone) are errors, and so is a key given twice in one object; [options](../json-options.md)`::allow_invalid_utf8`
  puts U+FFFD in their place, `allow_duplicate_keys` lets the key through. A byte-order mark is not JSON. Nesting
  deeper than `options::max_depth` (512) is `depth_limit`.
- **Several values at the top level follow one another**, with or without white space between them (`1 2[3]{}`),
  as Go's `Decoder` reads them: a reader of NDJSON reads a value a line.
- **A token cut by the end of a block is not a case of its own.** The scan of a string, a number or a word stops
  where the data ends and goes on from there when the next block comes; the part of a string already decoded is
  kept, so a long string trickling in a byte at a time is scanned once. A block too small for a token grows: 8 KB
  (`config::io_buffer_size`), then twice the size, and so on up to `options::max_token_size` (64 MB), past which
  a token or a value read whole is `out_of_range`: memory a stream from the network asks for is bounded. The keys
  the objects open keep for the check of a key given twice are bounded by it too, and the room they took stays
  with the reader after the objects close ([How it works](#how-it-works)).
- **The text of a token is a slice of the reader's memory**, which the reader writes over: a text kept past the
  next call is copied ([token::text](../json-token/text.md)).
- **A value read whole is gathered in the block first**, its end found by counting its brackets outside its
  strings, and then parsed as [json::parse](../json/parse.md) parses a text: a value read whole needs the memory of
  its text once, as it needs the memory of the tree anyway.
- **The state holds the text or the stream** (an `io::reader`, which holds what it was made of), the block and the
  brackets open; the state no handle holds is the collector's, and the rest of the input is not read.

### From code written for Go

| With Go | With sgcl::encoding |
|---|---|
| `json.NewDecoder(r)`, v2 `jsontext.NewDecoder(r)` | `json::reader(in)`, `json::reader(text)`; `async_next`, `async_read`… in a task |
| `Decoder.Token`, v2 `ReadToken` | `next()`; a key is a token of its own kind, the text of a string decoded |
| `Decoder.More` | `more()` |
| `Decoder.Decode(&v)` into `any`, v2 `ReadValue` | `read()`, a [json](../json/README.md) |
| `Decoder.Decode(&s)` into a struct | `read<T>()`, the fields by [describe](../../core/field_list/README.md) |
| v2 `SkipValue` | `skip()` |
| `InputOffset`, v2 `StackDepth` | `offset()`, `depth()` |
| `SyntaxError.Offset` | `last_error()->offset()`, and `line()` and `column()` too |
| v2 `AllowDuplicateNames`, `AllowInvalidUTF8` | `options::allow_duplicate_keys`, `allow_invalid_utf8`; the defaults are v2's |

## How it works

Making a reader is one managed allocation, its state of 960 bytes; a stream read with `comments`,
`trailing_commas` or `json5` makes the source that translates it besides (below). Every operation reaches the state
through the handle's one word, and its test for an empty handle is one comparison of that word with null, on the
word the call loads anyway. Measured on a document of 100 bytes read token by token (about 0.45 µs), the making
costs the thread that reads about 15 ns, and the collector's thread under 0.3 µs. [json::parse](../json/parse.md)
of a stream keeps the same state on its own stack, not in managed memory.

What the reading works in, the state holds, made at its first use, and the collector counts all of it when it decides to
start a cycle. The block of a stream and the room a string is decoded in are managed memory, since the tokens it hands
out are slices of them; a buffer that grows moves into one twice the size. The brackets open and the keys kept for the
check of a key given twice, about 40 bytes a key of the objects open, are plain memory the collector counts as it counts
its managed pages, grown in place where the system can; the first 32 brackets, 2 objects, 8 keys and 64 characters of
keys lie in the state, so a small document makes no block at all. The reader gives the brackets and the keys back where
its work ends — at the end of the input and at an error, where [depth](depth.md) goes on answering the levels open
when the error stopped it — and when a value at the top level closes, an array as an object, the blocks of the keys keep
at most 64 KB of room each, for the values that follow. A reader let go of before its end keeps what it holds until the
sweep: its state of 960 bytes, its block (8 KB, or what the longest token or value read whole made it), and the room of
the largest object read inside the top-level value still open, about 40 bytes a key; a reader let go of inside an object
of 100 000 keys keeps about 4 MB. Counted, it starts the next cycle sooner: 800 readers of such an object, let go of one after another, peaked
at 37 to 42 MB. A reader in a relaxed mode is the one exception: the translation of what it reads (below) and the places
where the translation departs from the text, 16 bytes each, are plain memory, which the collector does not count, kept
until the sweep. The state and its buffers are freed in the sweep, on the collector's thread.

A reader of a text reads it where it lies. A reader of a stream refills its block, a managed one of its own, when a
token needs more than the block holds: by the stream's `read` on the thread that calls a method, into the room left in
the block, or by its `async_read` in an `async_` form, given that room with the block as its owner. Over a source that
has `async_read` alone, directly or through one of io's wrappers, whose `read` would go through io's
[bounce](../../io/reader/read.md#how-it-works), a read of the stream is one task a refill, run on the
[scheduler](../../async/scheduler/README.md)'s workers and waited for, on the reader's own block; no copy block per
read. A refill costs the switch to a pool thread and back and the task's frames (the library's and the source's own
`async_read`'s), left to the collector. A long token costs what it costs over a synchronous stream: the block grows by
doubling, and each refill reads into the room left.

A stream read with `comments`, `trailing_commas` or `json5` ([options](../json-options.md)) is read whole at the first
read, at most `max_token_size` + 1 bytes of it (the byte past `max_token_size` is `out_of_range`), then translated to
the strict JSON it stands for and tokenized from the translation: memory at the peak about 3 bytes a byte of the
stream (the bytes as they are gathered, the text and its translation), time linear in the stream. Over a source that
has `async_read` alone, that whole read is a task run once and waited for.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](json-reader.md) | an empty reader, a reader of a text or of a stream, or a copy that shares one |
| `(destructor)` | drops the handle; the state is left to the collector, and the rest of the input is not read |
| [operator=](operator_assign.md) | the handle of another reader: both share its state |

#### Reading

| Function | Description |
|---|---|
| [next, async_next](next.md) | the next token |
| [more, async_more](more.md) | checks whether the array or the object open has another element |
| [read, async_read](read.md) | the next value whole, as a json or as a type of the program |
| [skip, async_skip](skip.md) | checks the next value and passes over it |

#### Observers

| Function | Description |
|---|---|
| [last_error](last_error.md) | the error the reader stopped at |
| [offset](offset.md) | the byte of the input where the next token starts |
| [depth](depth.md) | the number of arrays and objects open |
| [operator bool](operator_bool.md) | whether the handle holds a reader |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles are one reader |

## Complexity

`next`, `more` and `skip` look at each byte of the input once, a token cut by a block included; `read` looks at
the bytes of a value twice, once to find its end and once to parse it.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // NDJSON: one value a line
    string log = "{\"level\": \"info\", \"msg\": \"started\"}\n"
                 "{\"level\": \"warn\", \"msg\": \"slow disk\", \"ms\": 812}\n";
    encoding::json::reader lines(log);
    while (lines.more()) {
        auto entry = lines.read();
        if (!entry) {
            break;
        }
        println("{}: {}", (*entry)["level"].as_string(), (*entry)["msg"].as_string());
    }

    // The tokens of a text, with their depth
    encoding::json::reader tokens(string(R"({"id": 7, "tags": ["a", "b"]})"));
    while (auto t = tokens.next()) {
        println("{}{}", string(tokens.depth() * 2, ' '), t->text());
    }

    // An error, with its line and column
    encoding::json::reader bad("[1,\n 2,\n ]");
    while (bad.next()) {
    }
    println(bad.last_error()->message());
}
```

Output:

```text
info: started
warn: slow disk
  {
  id
  7
  tags
    [
    a
    b
  ]
}
3:2: invalid character ']' where a value was expected
```

## See also

- [json::token](../json-token/README.md): what `next` returns
- [json::writer](../json-writer/README.md): JSON written piece by piece
- [json](../json/README.md): the value; [json::parse](../json/parse.md): a whole text or stream at once
- [json::options](../json-options.md): what the reader accepts
- [field_list](../../core/field_list/README.md): the types of the program `read<T>` reads
- [error](../error/README.md), [errc](../errc.md): what `last_error` holds
- [io streams](../../io/README.md)
- [family::token_reader](../family/token_reader.md): the family it declares
- [sgcl::encoding::json](../json/README.md)
