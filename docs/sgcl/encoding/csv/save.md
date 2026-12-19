[sgcl](../../README.md) › [encoding](../README.md) › [csv](README.md)

# sgcl::encoding::csv::save, async_save

```cpp
template<class R>
static expected<void, error> save(const string& path, const R& records);                             // (1)
template<class R>
static async::task<expected<void, error>> async_save(string path, R records)                         // (2)
    noexcept(/* see below */);
template<class R, class T>
static expected<void, error> save(const string& path, const R& records,                              // (3)
                                  const mapper_view<T>& view);
template<class R, class T>
static async::task<expected<void, error>> async_save(string path, R records, mapper_view<T> view)    // (4)
    noexcept(/* see below */);
```

Writes the records into a file, made or written over: each element of `records` as
[writer::write](../csv-writer/write.md) writes it. A value of a type with `describe(field_list&)` is a record of
its fields, and the first one writes the header of their names before it; an element that is a range of texts is a
record of those texts, with no header. When the writing or the closing of the file fails, the file is removed.

1. Writes on the thread that calls it.
2. The same in a task: the writing runs on the [blocking pool](../../async/spawn_blocking.md), and the task waits for it
   without holding its worker. The path and the records are taken by value and made the task's own at the call,
   before the task exists: the caller's records may be gone as soon as the call returns. What is copied and what is
   shared is under [How it works](#how-it-works).
3. and 4. The records through a [view](../../core/mapper_view/README.md) of `T`, as [stringify](stringify.md)`(records,
   view)` writes them: values of any `T`, with `describe` or without, never rows of texts. (4) in a task, which holds
   its own path, records and view, made its own as in (2); it takes every `records` that (3) takes.

## How it works

(2) and (4) are plain calls that make the records owned, then the task; the writing is (1) or (3) on the blocking
pool. What happens to `records` at the call:

- **Moved, no copy:** an owning range — a `vector` or a `std::vector` of the records, whose rows in (2) are values of
  a type with `describe`, [rows](../csv-row/README.md) of a reader, or rows of `string` or `std::string`. The task
  holds the records it was given.
- **Kept, no copy:** a [slice](../../core/slice/README.md), which holds its owner. The task shares its elements with
  the owner: a change made to them before the task writes them is written.
- **Copied:** records that view memory they do not own — a `std::span`, a view of `std::views` over a container —
  into a `vector` of the records; in (2), also rows of texts that view their characters (a `string_view`, a
  `const char*`, a `std::span` as a row) into a `vector` of rows of `string`. The caller's memory may change or end after the call; the task writes what that memory held at
  the call.

A record is moved or copied as itself: a field that holds a handle or a slice still shares what it points to. The
copy is the one cost beyond the writing: linear in the records, made once, and its memory held until the task ends.
In (4) the records are values of `T`, never rows of texts: a range of them is moved, kept or copied as above.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file |
| `records` | (1–2) a range of values of a type with `describe`, or of ranges of texts; (3–4) a range of values of `T` |
| `view` | (3–4) the view the records are written through |

## Return value

Nothing, or the [error](../error/README.md): `errc::io` with the stream's error in `io_error()` when the file cannot be
made, the writing or the closing fails, or a field has no text in CSV (its `unsupported_value` is the code of the
stream's error). The error has no place: its message is `input/output error: ` and the stream's message.

## Complexity

- (1), (3) Linear in the size of the text written.
- (2), (4) The same, and linear in the records at the call for records that do not own their data.

## Exceptions

- (1) What `describe` of the element type throws, and the conversion of an element to text.
- (2), (4) At the call, what making the records owned throws: the move of `records`, or the copy of a record and the
  view's own functions for records that view memory. None — the call is noexcept — when the records move without
  throwing, or are copied out of contiguous memory by copies that cannot throw (rows of texts made into strings
  among them). What the writing throws comes out of the task's `co_await`.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct city {
    string name;
    int people = 0;

    void describe(field_list& f) {
        f.add("name", name);
        f.add("people", people);
    }
};

int main() {
    vector<city> cities;
    cities.push_back(city{"Oslo", 709037});
    cities.push_back(city{"Bergen, the old capital", 291940});
    encoding::csv::save("cities.csv", cities).value();
    print("{}", io::read_text("cities.csv").value());

    vector<vector<string>> table;
    table.push_back(vector<string>{"x", "y"});
    table.push_back(vector<string>{"1", "2"});
    encoding::csv::save("table.csv", table).value();
    print("{}", io::read_text("table.csv").value());
}
```

Output:

```text
name,people
Oslo,709037
"Bergen, the old capital",291940
x,y
1,2
```

## See also

- [load](load.md): the records of a file as values
- [stringify](stringify.md): the records as a text
- [writer::write](../csv-writer/write.md): a record into a stream
- [sgcl::encoding::csv](README.md)
