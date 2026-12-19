[sgcl](../../README.md) › [io](../README.md)

# sgcl::io::buffered_reader

```cpp
#include <sgcl/io/buffered.h>   // or <sgcl/io.h>

namespace sgcl::io {
    class buffered_reader : public mixin::reader<buffered_reader> {
    public:
        using families = sgcl::families<family::closer, family::reader>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`io::buffered_reader` is a reader with a buffer in front of any other: Go's `bufio.Reader` and `bufio.Scanner` in one
class. The stream underneath is read in blocks of `config::io_buffer_size` (8 KB) into a managed `array<byte, N>`
held by a `tracked_ptr` — one object without a header, `config::page_size / config::io_buffer_size` of them (eight)
to a page — and the reader hands out lines, tokens and prefixes as [slices](../../core/slice/README.md) of that block:
`string_slice`, the characters in the block and the block held. Nothing is allocated per line on the calling
thread, which is what Go's `Scanner.Bytes()` costs (a line read in a task costs the frame of its task,
[async_read_line](read_line.md#how-it-works)), and the stream is read once per 8 KB whatever the lines; a line kept
is copied first, `string(line)`, one managed allocation, Go's `Scanner.Text()`.

It is a handle of one word, a `tracked_ptr` to the reader's state (its block, its position, its bound, the error
`lines()` ended on), made by the constructor over any stream held as an [io::reader](../reader/README.md):
`io::buffered_reader in(f);` over a [file](../file/README.md), a [buffer](../buffer/README.md), a connection, `io::stdin`; an
empty one (a default-constructed value or file) is refused at the call with `std::invalid_argument`. Copies share
the state, as the copies of a `file` share the file. `std` has no counterpart: an `std::istream` buffers inside its
`streambuf` and `std::getline` copies every line into a `std::string`.

## Rules

- A copy is the same reader: one block, one position. What one copy reads the other does not see again; passed by
  value into a task, the copy keeps the reader alive for as long as the task runs. Two readers made over the same
  stream are two blocks and two positions, each reading what the other has not taken.
- A default-constructed reader holds no state (`!r`), nor does a copy of one: `operator bool` and `==` work on it, and
  every other operation throws `std::logic_error` at the call, an async form before its task is made.
- A line is a `string_slice` into the reader's block, valid as text until the next read: the block is reused,
  so a line kept across reads is copied first (`string(line)`). The slice holds the block, so it is never
  dangling, but its characters are those of the moment it was made only until the reader reads again. It has the
  text interface (`contains`, `starts_with`, `find`, `trim`, `substr`, `==` with a literal): a line is inspected
  where it lies. [peek](peek.md) returns a `slice<const byte>` of the block the same way.
- A line longer than the block is assembled in a vector the reader owns, and the slice is of that vector's buffer,
  held likewise: nothing is lost, and nothing is bounded unless [set_max_line](set_max_line.md)
  gives a bound. A file is trusted; a reader over a socket sets one. The vector keeps its room for the next long
  line up to 32 KB (four blocks); past that, the next read starts a new one, so a reader that once read a line of
  megabytes does not hold them for the rest of its life (the slice of that line keeps its vector while it is held).
- One thread or task at a time on one reader.
- The reader closes nothing by itself: [close](close.md) closes the stream underneath. Its
  destructor runs on the collector's thread, after the sweep that finds it dead.

## How it works

Every operation reaches the state through the handle's one word, and its test for an empty handle is one comparison of
that word with null, on the word the call loads anyway. The throw is a call out of line, which an operation on a
handle that holds a reader never makes: measured on [read_byte](read_byte.md) and
[lines](lines.md), neither is slower for the test.

The block is refilled by one read of the stream underneath into the block itself, and a [read](read.md) of at least
the block's size into an empty block goes to the stream directly, into the caller's memory. Over a stream that gives
only `async_read`, directly or through one of the library's wrappers (`limit_reader`, `tee_reader`,
`transform_reader`, `multi_reader`, another `buffered_reader`), a synchronous refill starts that read on the block
and waits for it, with no block of its own per refill, and a read of 8 KB or more into an empty block refills the
block as well, then gives what it holds: such a stream is never read through the
[bounce](../reader/read.md#how-it-works) of the value, so no read costs a block of `out`'s size. Over another
`buffered_reader`, that read is the inner reader's `async_read` on the outer's block for a room of 8 KB (the inner
hands the room straight to the stream when it holds nothing, else it copies what it holds), and the
inner's `read` for a smaller room behind held bytes: one task at most, and a copy.

The derived reads over such a stream — [read_all](../mixin/reader/read_all.md) and
[read_all_text](../mixin/reader/read_all_text.md) on the calling thread — run their form for a task once and wait
for it, through the reader's `async_read`, which gives what the block holds first and then hands a room of 8 KB or
more straight to the stream, and fills a smaller room, at the end of a block, from the reader's own block, one copy
more for those bytes: the stream is given the blocks of [io::read_all](../read_all.md) (8 KB, then 32 KB), and the
reader's 8 KB block only for a room under 8 KB. Each call of `read_all` or `read_all_text` makes its first 8 KB
block even at the end of the stream, garbage the sweep frees later.

[read_full](read_full.md) is the reader's own. A record the block holds whole, the common call, is one copy out of
the block: no read of the stream, no task, no allocation. A call the block cannot serve copies what it holds and
reads the rest: over a stream with a `read` of its own, straight into the caller's memory while 8 KB or more is
left and by refills of the block below that; over a stream that gives only `async_read`, a rest under 8 KB by
refills of the block, one task spawned and waited for a refill and no block beside the reader's own, and a rest of
8 KB or more through one managed block of up to 1 MB, which the stream's `async_read_full` fills a chunk at a time,
one task a chunk ([io::read_full](../read_full.md#how-it-works)). Records of a few bytes over such a stream cost one
task a refill, a refill a piece the stream gives, at most 8 KB, and nothing per call. Through a `limit_reader`,
`tee_reader`, `transform_reader` or `multi_reader` over the reader, a `read_full` under 8 KB (a `limit_reader`'s cut
to what remains) loops over the reader's `read`, the same copy or refill, and one of 8 KB or more fills one block of
up to 1 MB by its form for a task, one task a megabyte, through the reader's `async_read`, as `read_all` reads.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](buffered_reader.md) | makes a reader over a stream, or an empty handle |
| `(destructor)` | lets go of the state; the reader is the collector's when no handle holds it |

#### Reading

| Function | Description |
|---|---|
| [read, async_read](read.md) | reads bytes, from the block first |
| [read_full](read_full.md) | fills the whole buffer, from the block first, or says why not |
| [read_byte](read_byte.md) | reads one byte |
| [peek](peek.md) | the next bytes, not consumed |
| [discard](discard.md) | skips bytes |

#### Lines and tokens

| Function | Description |
|---|---|
| [read_line, async_read_line](read_line.md) | the next line, without its end |
| [read_until, async_read_until](read_until.md) | the next token, up to a delimiter and with it |
| [lines, async_lines](lines.md) | the lines of the stream as a range |
| [last_error](last_error.md) | the error the lines ended on |
| [set_max_line](set_max_line.md) | bounds the length of a line |
| [max_line](max_line.md) | the bound of a line |

#### Observers

| Function | Description |
|---|---|
| [buffered](buffered.md) | the number of bytes in the block, not yet read |
| [underlying](underlying.md) | the stream underneath |
| [operator bool](operator_bool.md) | checks whether the handle holds a reader |

#### Closing

| Function | Description |
|---|---|
| [close, async_close](close.md) | drops what is buffered and closes the stream underneath |

#### From io::mixin::reader

The rest of a reader over `read` and `async_read` ([mixin::reader](../mixin/reader/README.md)); the reader's own
[read_full](read_full.md) hides the provider's.

| Function | Description |
|---|---|
| [async_read_full](../mixin/reader/read_full.md) | fills the whole buffer, in a task |
| [read_all, async_read_all](../mixin/reader/read_all.md) | everything to the end of the stream, as bytes |
| [read_all_text, async_read_all_text](../mixin/reader/read_all_text.md) | everything to the end of the stream, as a string |
| [copy_to, async_copy_to](../mixin/reader/copy_to.md) | the stream to its end, written to a writer |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | checks whether two handles are the same reader |

## Complexity

The stream underneath is read once per 8 KB, whatever the lines; a line end is found 64 bytes at a time by a mask
kept between calls (`memchr` for a tail under 64 bytes), and a line read on the calling thread costs no allocation
unless it is longer than the block, one read in a task the frame of its task.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffered_reader in(io::buffer("alpha\nbeta\r\ngamma"));
    io::buffered_writer out(io::stdout);
    size_t n = 0;
    for (auto line : in.lines()) {  // numbered lines, as cat -n
        out.write(to_string(++n));
        out.write("  ");
        out.write(line);  // the line from the block: no string made
        out.write(byte('\n'));
    }
    out.flush();
    return in.last_error() ? 1 : 0;
}
```

Output:

```text
1  alpha
2  beta
3  gamma
```

## See also

- [buffered_writer](../buffered_writer/README.md): the same in front of a writer
- [io::reader](../reader/README.md): what the reader is made over
- [file](../file/README.md): what is usually underneath
- [slice](../../core/slice/README.md): what a line is
- `tests/io/buffered.cpp`: lines with and without terminators, a line as a slice holding the block, a line longer
  than the block, the bound, `read_until`, `peek`, `discard`, the async forms
