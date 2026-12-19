[sgcl](../../README.md) › [encoding](../README.md) › [avro](README.md)

# sgcl::encoding::avro::decode

```cpp
template<class T>
static expected<T, error> decode(span<const byte> data, const avro_schema& writer,                 // (1)
                                 const mapper<T>& m = mapper<T>(), const avro_options& o = {});
template<class T>
static expected<T, error> decode(span<const byte> data, const avro_schema& writer,                 // (2)
                                 const avro_schema& reader, const mapper<T>& m = mapper<T>(),
                                 const avro_options& o = {});
```

1. A value of `T` from the binary encoding of `writer`: each field into the entry of its name, a field with no
   entry skipped.
2. The same through the reader's schema ([schema resolution](README.md#rules)): the datum read as `writer` wrote it,
   given as `reader` describes it.

An entry's own mapper takes its place over that entry's values, through its `optional`s, pointers, containers and a
map's values, and `m` over every value of `T`. A value whose mapper has a value form with a setter (a number from ten
times it, a number from its text, a record from one value) is read as the schema's type at that place gives it into
the setter's type and given to the setter: `type_mismatch` where the schema's type does not fill the setter's (an
`int` where it takes a text), `invalid_value` with the setter's words where it refuses; a record with named entries
is read by them, the null of a union empties the `optional` and calls no setter. A form over a map's key type is not
applied: a key is read by its type's `from_text`.

The whole of `data` is the datum: bytes after it are an error. A decimal's bytes are read into a text entry as the
number's digits, at most 1024 bytes and a text of 3072 digits with the scale's zeros.

The program's code runs inside the walk — a mapper's setter, a type's `from_text` (a map key's among them), a
`describe` run on each object of a class with virtual functions, the operations of a container of the program's own
type (neither the library's nor std's: its `clear()`, its additions, its iterator). One that empties an `optional`
whose value is being read, or changes what holds it, throws `std::logic_error` before another field is read into it,
and before a value is read into or put into a container that change took away. A new object a `tracked_ptr` is set to
is held until its fields are read, whatever a setter does to that pointer meanwhile. Not seen: an `optional` emptied
and filled again (the reading goes on into the value there then, whole). A limit: a text value whose own type's
`from_text` destroys an object that holds the value's place — its `optional`, an `optional` or a pointer's object
above the record it lies in, a container's element above it — is assigned into the destroyed place before the reading
can see it (the library sets the place as soon as `from_text` returns); the reading throws right after it ([How it
works](#how-it-works)).

## How it works

The datum is decoded into `T` as it is read, its depth held to `max_depth`, 128 and what the thread's stack holds
([avro](README.md#how-it-works)). What it walks is bounded by its bytes whatever the schema's shape: at most 1024
values, its schema's free walk (the values any datum of the root walks, at most 1024 and 16 a byte of the schema's
text) and 16 a byte of the datum; the root's whole walk is charged first, then each block of an array or a map its
count times its item's walk and each union value its branch's walk.

The walk counts the calls of the program's code it makes (a setter that is no member, a `from_text`, a `describe`, a
program's own container's operations) and, before a record's next field after such a call, reads again each
`optional` it is reading into and the object a pointer leads to it stands in, one comparison a field when no code ran;
so too after an element or a map's value is read apart, before the container takes it, after each call of a container
of the program's own that core builds apart or gathers that no read follows (its default constructor, an add that gives
a new container, its constructor from two iterators, the assignment of what core built), and after a map key's
`from_text`, before its value is read. A map key whose text is not the library's own (a string's, a number's, a
boolean's) is made by its type's `from_text`, counted. Whether a container is the program's own is told by its type's
name when the walk reaches it (a few characters compared): a container of the library or of std pays nothing more an
element. A `bytes` value into a contiguous byte type of the program's own is set at once, by its `resize` and one copy
into its `data()`, wherever it lies: after its `resize`, its `data()` and its `size()`, each counted as the program's
code, the places the walk stands in are read again, and one that changed throws before the copy (below an `optional`
the `resize` may empty it). A `resize` that leaves the container shorter than the value ends the reading in
`type_mismatch` with nothing copied, never a copy past its end. One of the library's or std's is copied at once. A text
value's `from_text` is followed at once by the library's assignment of the place, with no point between where the walk
could look: the places the walk stands in are read again after it, outermost first, then the value's own levels of
`optional`, and one that changed throws before the reading goes on; the assignment into a place its own `from_text`
destroyed stands until the library's setting of a place from a text lets the walk look between the two. A new object a pointer is set to is held by a
tracked word on the walk's stack while its fields are read: a level of a chain of pointers costs about 8 ns and 180
bytes of stack more than it did (a record of eight links about 11 % slower to read).

(2) makes a plan of the pairs of the writer's and the reader's types the datum reaches, each made and checked once when
first reached (a record's writer fields mapped to the reader's, a reader union's branch found, the reader's defaults
copied as the bytes the schema encoded them to when it was parsed), so a value costs its own bytes, not a search through
the schemas; the plan is the call's, made again by the next call; its lists are plain memory the thread lends to the
call and takes back when it returns, so a loop of resolved decodes leaves nothing of them behind and, after its first
call, allocates nothing for them (a plan of more than 16 pairs adds an index of its own, freed as the call returns).
Making it is bounded as [can_read](can_read.md)'s, by 16
steps a byte of the two schemas' texts and 4096. A writer's field goes to the first reader field of its name or with it
as an alias.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the datum |
| `writer` | the schema it was written with |
| `reader` | the schema it is read as |
| `m` | the entries and how they are set; `T`'s own by default |
| `o` | the bounds ([avro_options](../avro_options.md)) |

## Return value

The value, or the [error](../error/README.md) with the byte where it stopped: `unexpected_end`, `syntax` (bytes
after the datum), `out_of_range` (a union's branch, an enum's index, a number its member cannot hold: a negative
one for an unsigned enum or integer), `invalid_utf` for a string, `type_mismatch` for
a value its entry, or a value form's setter, does not take or a reader's schema that does not resolve (two writer
fields read into one reader field among them), `invalid_value` for a value a setter refused, with its words,
`missing_field` for a reader's field with no default the writer lacks, `depth_limit` past the
options or 128 levels, or for a nesting the thread's stack cannot hold (`"values nested past what the thread's stack
holds"`), `limit_exceeded` past the options, past the values a datum may walk (`"values walked past 1024 and 16 a
byte of the data"`), past the resolution's steps, or for a decimal read as a text past 1024 bytes or of a scale
past 3071.

## Complexity

Linear in the datum and the schemas' texts.

## Exceptions

- `std::logic_error` when the program's code emptied an `optional` the walk is reading into, or changed what holds it
  (`"a container or an optional the walk is inside was changed by the program's code while it was read"`).
- What the program's code throws (a setter, a `from_text`, a `describe`).

The value being read is dropped.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct user {
    string name;
    int64_t id = 0;
    optional<string> email;

    void describe(field_list& f) {
        f.add("name", name);
        f.add("id", id);
        f.add("email", email);
    }
};

int main() {
    auto schema = encoding::avro_schema::of<user>();

    auto bytes = encoding::avro::encode(user{"Ann", 7, nullopt}, schema);
    auto ann = encoding::avro::decode<user>(bytes, schema).value();
    println("{} {} {}", ann.name, ann.id, ann.email.has_value());
    encoding::avro_schema names(R"({"type": "record", "name": "user",
                                     "fields": [{"name": "name", "type": "string"}]})");
    println(encoding::avro::decode<user>(bytes, schema, names)->name);
    bytes.resize(3);
    println(encoding::avro::decode<user>(bytes, schema).error().message());
}
```

Output:

```text
Ann 7 false
Ann
offset 1: a length past the end of the data
```

## See also

- [encode](encode.md)
- [decode_json](decode_json.md)
- [sgcl::encoding::avro](README.md)
