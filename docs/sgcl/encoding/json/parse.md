[sgcl](../../README.md) › [encoding](../README.md) › [json](README.md)

# sgcl::encoding::json::parse, async_parse

```cpp
static expected<json, error> parse(string_view text) noexcept;                                  // (1)
static expected<json, error> parse(string_view text, const options& o) noexcept;                // (2)
static expected<json, error> parse(const io::reader& in);                                       // (3)
static expected<json, error> parse(const io::reader& in, const options& o);                     // (4)
static async::task<expected<json, error>> async_parse(const io::reader& in) noexcept;           // (5)
static async::task<expected<json, error>> async_parse(io::reader in, options o) noexcept;       // (6)
template<class T> static expected<T, error> parse(string_view text);                            // (7)
template<class T> static expected<T, error> parse(string_view text, const options& o);          // (8)
template<class T> static expected<T, error> parse(const io::reader& in);                        // (9)
template<class T> static expected<T, error> parse(const io::reader& in, const options& o);      // (10)
template<class T>
static async::task<expected<T, error>> async_parse(const io::reader& in) noexcept;              // (11)
template<class T>
static async::task<expected<T, error>> async_parse(io::reader in, options o) noexcept;          // (12)
template<class T> static expected<T, error> parse(string_view text, const mapper<T>& m);        // (13)
template<class T>
static expected<T, error> parse(string_view text, const mapper<T>& m, const options& o);        // (14)
template<class V, class T>
static expected<V, error> parse(string_view text, const mapper<T>& m);                          // (15)
template<class V, class T>
static expected<V, error> parse(string_view text, const mapper<T>& m, const options& o);        // (16)
template<class T> static expected<T, error> parse(const io::reader& in, const mapper<T>& m);    // (17)
template<class T>
static async::task<expected<T, error>> async_parse(io::reader in, mapper<T> m) noexcept;        // (18)
```

The one value of a text or of a stream, with nothing but white space around it: Go's `json.Unmarshal`.

- (1–2) The value of `text`, as a tree.
- (3–4) The value of the stream `in`, read to its end on the thread that calls: the whole stream is one value.
- (5–6) The same in a task, `co_await json::async_parse(in)`: the stream is read with `co_await`, and the worker
  is free while it waits.
- (7–12) The same as a program's `T`: a type described by its fields ([field_list](../../core/field_list/README.md)) or any kind
  a field may have, `json::parse<user>(text)`. The members are read into the fields by their names; a key no
  field has is skipped, unless `options::reject_unknown_fields`; a field that is not there keeps its value,
  unless it is `required()`. An integer field takes a number whose value is an integer, `1.0` and `1e2` among
  them, which Go's v2 refuses. No tree is made on the way.
- (13–18) The same through a [mapper](../../core/mapper/README.md) of `T`: the members are read into the mapper's
  writable entries, through their setters — a setter that refuses is `invalid_value` at the entry's path, with its words
  (`1:10 /email: not an e-mail address`); a key of an entry the mapper only reads, or of none, is skipped; every `T` the
  value holds is read through `m` too. (13–14), (17–18) read a `T`; (15–16) a `V` holding `T`s,
  `json::parse<vector<user>>(text, m)` (taking part when `V` is not `T`). An object is read into the entries whatever
  kind `T` is — a record, and a pair, a tuple, a fixed array or a container alike, what [stringify](stringify.md) writes
  for a view with a readable entry — and any other value as `T`'s kind reads it; a scalar's named entries are its
  representations, read from an object of exactly one of them (a representation's value alone: its constraints, `min` to
  `one_of` of [field_options](../../core/field_options.md), are not checked), the form stringify writes, or as `T`'s
  kind reads it where stringify wrote the scalar itself (omit_empty taking every readable representation out). A map
  written under a view with no readable entry (a mapper's entries that only set) is written as the map, and it is not
  read back through that mapper: its keys are no entries, each skipped as a key of no entry is, and the map read is
  empty. A program that writes such a map gives its view a readable entry, or writes and reads the map's type under no
  view.

What a parse accepts is RFC 8259 with the defaults of Go's v2: invalid UTF-8, a lone surrogate (`"\ud800"`) and a
key given twice in one object are errors, and arrays and objects nest at most 512 deep;
[options](../json-options.md) change each.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, UTF-8 |
| `in` | the stream the text is read from, to its end |
| `o` | what the parse accepts; the defaults when not given |
| `m` | the mapper the `T`s are read through |

## Return value

The value, or an [error](../error/README.md) that says why and where: the code ([errc](../errc.md)), the byte of the
input, the line and the column — `1:13: invalid character ']' where a value was expected`, the same words and
place from a text and from a stream holding it. A number out of a double's range (`1e400`) is `out_of_range`, a
key given twice `duplicate_key`, nesting past `max_depth` `depth_limit`, a text that ends early or holds no value
`unexpected_end`, anything but white space after the value `syntax` (`1:10: invalid character 'x' after the
value`), a stream that fails `io` with the stream's [io error](../../io/error/README.md) inside. (7–12) add the
path of the value that failed as a JSON Pointer: `1:51 /manager/age: expected an integer, found a string`,
`type_mismatch`; `missing_field`, `unknown_field`, and `out_of_range` for a number a field cannot hold. Below its
first 32 levels the reading takes no stack a level, but for a vector, a deque or a list of values and a list of
pointers, read by calls inside the container's own reading (each element made apart and added whole), and for a
setter whose value it cannot make apart (none of a [mapper](../../core/mapper/README.md)'s: each gives its setter a
place or a value to make), read by calls: where the thread's stack runs low under one, `depth_limit` with `nesting
too deep for the thread's stack (read by calls: the elements of a vector, a deque or a list of values or of a list of
pointers, or a setter's value with none of its own to make)`. A setter must not change the count of a container being
read (an element's setter that adds to or erases from the vector, deque or list its element is read into): read by
calls, the elements read are added at the container's end one by one after what the setter left there; a vector or
a deque of pointers read below the first 32 levels refuses it instead, `unsupported_value` with `the program's code
changed the count of a container being read (a setter)` and the path of the element read next. That is the one place
where the result depends on the depth of the value.
What a type's own `from_text` or `from_json` returns is assigned by core into the value's place straight after it, with
no test between them: a function that empties, moves or frees what holds that place (the optional the value lies in, a
vector's element above it, through state the program keeps) has its result assigned to a place that is gone. It is a
limit of core's, which core's change lifts (DESIGN 1511); until then a `from_text` or a `from_json` must not do it.

The program's code the reading runs (a setter, a value form, a field's `from_text` or `from_json`, a key's `from_text`,
the `describe()` of a type described object by object, a container of the program's own, a map of keys that run the
program's code to compare, a field's constraint whose check calls a type's own `to_text` or the count of a container of
the program's own) may empty or change, through state the program keeps, what holds a value being read: the optional it
lies in, the variant whose alternative it is, the container whose element it is, at any level above it. The reading
keeps the way to each value it fills, each holder and index from the value at the top down, and asks it again after each
such call, before it gives a setter its value or a set, a map or an immutable sequence its elements, counts a vector or
a deque of pointers, looks a key up, or returns to core's reading of a vector, a deque or a list, and inside core's
reading of a container of the program's own that core builds apart or gathers, after each of its calls that no read
follows (its default constructor, an add that gives a new container, its constructor from two iterators, the
assignment of what core built); a map's keys, which
core makes again and puts into a map of its own while it takes the map's values in, are asked between one key and the
next and before core assigns the map: a value found gone (its optional emptied, another alternative, moved elsewhere)
ends the parse with `std::logic_error`, nothing written into or read from what the program's code destroyed. An object
behind a pointer is held while its value is read: the pointer emptied, the object is read whole and goes with its last
holder. Not counted as the program's code: the constructors, the destructors and the moves of the program's types, the
optional's and the variant's own making of a value, which the reading runs where it makes a value, and a comparison or a
hash of the program's that core runs while it puts an element into a set, inside one call of core's with no call of the
reading's between it and core's write into the set; one of them that empties a holder being read is not seen, a limit
that holds until core's value operations let the reading see it (DESIGN 1510), and until then such code must not do it.
Asking the way again walks it from the nearest object the reading holds above the value (one behind a pointer, an
element made apart), a step for each level between, never more than the depth reached (from text at most `max_depth`),
and only after a call of the program's code; a level whose code did not run compares a count and walks nothing.

## Complexity

Linear in the length of the text. A `T` (7–18) is read by calls for its first 32 levels and by a stack of its own below
them, through a mapper as well (a setter's call, a constraint's check, an entry's view, a value form and a
representation are steps of that stack, not calls): `max_depth`'s 512 levels fit on a thread of 128 KB. Below the 32,
each array and object is counted first by one pass over the value's text, because a container is made with its count of
elements before they are read. That pass keeps 16 bytes for each array or object that is not empty, for one value at a
time. The frames, the objects they hold while their fields are read and the way kept to each level (the place found
again after the program's code) keep about 205 bytes a level. A record's level keeps about 180 bytes more, the
reader's frame of its depth, which the calls keep as well: a chain of records read from text takes about 425 bytes a
level at its peak, the records included. A set's, a map's and an immutable sequence's
elements are made apart and moved in when the container's text ends; a vector's and a deque's pointers are made null
first and each object then made where its pointer lies, by the pointer's index. A vector, a deque or a list of values
and a list of pointers are read by calls inside the container's own reading, an element made apart and added whole, so
that no place inside the program's container is kept while the program's code runs, and so is what lies below them:
about 0.63 KB of the thread's stack for a record and its vector in an optimized build, so that about 170 records nested
through vectors of records fit on a thread of 128 KB.

## Exceptions

- (1–2) None.
- (3–4) What a read of `in` throws.
- (5–6), (11–12), (18) None from the call; awaiting the task throws what (3–4) or (9–10) throw.
- (7–10), (13–17) What the program's code that the reading calls throws: the constructors of `T` and of its fields,
  `describe`, a field's `from_text` or `from_json`, a mapper's setters; (9–10), (17) and what a read of `in` throws.
- (7–10), (13–17) `logic_error` when that code empties or changes what holds a value being read (Return value, above).

## Notes

The keys of one parse are made once: a thousand objects with the same fields share each key's string, and a
thread keeps the keys of up to 256 members of at most 32 bytes from one parse to the next.

`T` needs a default constructor: the value is made first and its fields read into it.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct user {
    string name;
    int age = 0;

    void describe(field_list& f) {
        f.add("name", name).required();
        f.add("age", age);
    }
};

int main() {
    encoding::json doc = encoding::json::parse(R"({"name": "Ala", "id": 123456789012345678901})");
    println("{} {}", doc["name"].as_string(), doc["id"].to_string());

    println(encoding::json::parse("[1, 2,]").error().message());
    println(encoding::json::parse(R"({"a": 1, "a": 2})").error().message());
    encoding::json::options lenient;
    lenient.allow_duplicate_keys = true;
    println(encoding::json::parse(R"({"a": 1, "a": 2})", lenient).value().to_string());

    auto u = encoding::json::parse<user>(R"({"name": "Ola", "age": 1e1, "city": "Kraków"})");
    println("{} {}", u->name, u->age);
    println(encoding::json::parse<user>(R"({"name": "Ola", "age": "old"})").error().message());
    println(encoding::json::parse<user>(R"({"age": 3})").error().message());
}
```

Output:

```text
Ala 123456789012345678901
1:7: invalid character ']' where a value was expected
1:10: duplicate key "a"
{"a":2}
Ola 10
1:24 /age: expected an integer, found a string
1:10 /name: missing field
```

A stream, read in a task:

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<int> program() {
    io::write_file("numbers.json", "[1, 2, 3]\n");
    auto file = io::open("numbers.json").value();
    auto numbers = co_await encoding::json::async_parse<vector<int>>(file);
    println("{}", numbers.value());
    co_return 0;
}

int main() {
    return async::run(program());
}
```

Output:

```text
[1, 2, 3]
```

A mapper whose setter checks what it is given:

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct account {
    string email;
    int age = 0;
};

int main() {
    auto form = mapper<account>({
        {"email",
         [](account& a, const string& v) -> expected<void, string> {
             if (!v.contains('@')) {
                 return unexpected(string("not an e-mail address"));
             }
             a.email = v;
             return {};
         },
         &account::email},
        {"age", &account::age, &account::age},
    });
    auto ok = encoding::json::parse(R"({"email":"ala@example.com","age":30})", form);
    println("{} {}", ok->email, ok->age);
    println(encoding::json::parse(R"({"email":"ala","age":30})", form).error().message());
    auto all = encoding::json::parse<vector<account>>(R"([{"email":"a@b"},{"email":"c@d"}])", form);
    println("{}", all->size());
}
```

Output:

```text
ala@example.com 30
1:10 /email: not an e-mail address
2
```

A pair through a mapper of named entries, from an object of the entries and from the pair's own array:

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

using interval = pair<int, int>;

int main() {
    const mapper<interval> m({{"from", &interval::first, &interval::first},
                              {"to", &interval::second, &interval::second}});
    println(encoding::json::stringify(interval{3, 7}, m).value());
    auto named = encoding::json::parse(R"({"from":3,"to":7})", m).value();
    auto plain = encoding::json::parse(R"([4,8])", m).value();
    println("{} {} {} {}", named.first, named.second, plain.first, plain.second);
}
```

Output:

```text
{"from":3,"to":7}
3 7 4 8
```

## See also

- [load](load.md): the value of a file, in one call
- [to_string](to_string.md), [stringify](stringify.md): the way back to a text
- [reader](../json-reader/README.md): a text read a piece at a time
- [mapper](../../core/mapper/README.md): a type read through setters
- [sgcl::encoding::json](README.md)
