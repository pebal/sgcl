[sgcl](../../README.md) › [encoding](../README.md) › [protobuf](README.md)

# sgcl::encoding::protobuf::decode, merge

```cpp
template<class T>
static expected<T, error> decode(span<const byte> data);                                          // (1)
template<class T>
static expected<T, error> decode(span<const byte> data, const options& o);                        // (2)
template<class T>
static expected<void, error> merge(T& message, span<const byte> data);                            // (3)
template<class T>
static expected<void, error> merge(T& message, span<const byte> data, const options& o);          // (4)
template<class T>
static expected<T, error> decode(span<const byte> data, const mapper<T>& m);                      // (5)
template<class T>
static expected<T, error> decode(span<const byte> data, const mapper<T>& m, const options& o);    // (6)
template<class T>
static expected<void, error> merge(T& message, span<const byte> data, const mapper<T>& m);        // (7)
template<class T>
static expected<void, error> merge(T& message, span<const byte> data, const mapper<T>& m,         // (8)
                                   const options& o);
```

1. A message of the type `T` from the wire format, read by the [rules](README.md#rules).
2. The same with the [options](../protobuf-options.md).
3. The message read into one there is, as protobuf merges: the fields given set, the repeated fields appended to, the
   messages merged, a map's entries put into the map the message holds (the value given winning for a key it holds).
   A fixed array's elements take the place of those it holds, N for N, each begun from its type's default: a field the
   data does not give is not the old element's, and a pointer gets an object of its own, the one it led to unchanged.
4. The same with the options.
5. to 8. The same through a [mapper](../../core/mapper/README.md) of `T`: its writable entries by their numbers
   ([field_options](../../core/field_options.md)`::number`), set through their setters (a refusal is `invalid_value`
   at the field's path); every message of `T` inside read through `m` too. A field the mapper does not write is
   passed over; the unknown fields are kept only by a default view's [keep_unknown](../../core/field_list/keep_unknown.md).
   A value whose mapper has a value form with a setter (an entry's own mapper over that entry's values, in its
   `optional`s, containers and a map's values) is read as the setter's value type and given to the setter: a repeated
   field of a packable type takes the packed and the unpacked spelling, every element given to the setter, a string
   type's occurrence one string. A merge (7–8) writes the elements such a field already holds through the form's getter,
   as [encode](encode.md) writes them (a set's or a list's of std's from copies made first, so a getter that erases
   one runs on no iterator of the set or the list), and reads them back through the setter before the new ones, each
   first apart, so that a refused one leaves the field as it was (Return value): the setter of an integer's, an enum's
   or a boolean's form runs once for an old element, which is then taken from where it was read; a floating number's
   (a signalling NaN would not come through a double unchanged) and another type's twice, apart and in its place. A
   value form whose setter takes a [json](../json/README.md), which protobuf has not to give, is `unsupported_value`.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes of one message |
| `o` | the depth, UTF-8 |
| `message` | the message read into |
| `m` | (5–8) the mapper the messages of `T` are read through |

## Return value

The message, or the [error](../error/README.md) with the offset of the field and the path of its names: `unexpected_end`
for a value cut short, `syntax` for a field number of 0 or past 2^29 − 1, a wire type of 6 or 7 or a group's end without
its start, `type_mismatch` for a wire type the field cannot have (a map's key of another wire type than its encoding's
among them), for a field whose type has a list or a map inside another field ("a repeated field inside another", "a
map inside another field": [Rules](README.md#rules)) and for a fixed array given another count of elements than its
length, a field given only as empty packed blocks being a count of 0 ("an array of another length than the field's"),
`out_of_range` for a varint past 64 bits or a value its member cannot hold (an enum's read as the
[rules](README.md#rules) say: an unsigned type's whole), `invalid_utf8`, `depth_limit`
for messages nested deeper than `max_depth` (or, in a map that already holds entries or a list, a `vector` or a `deque`
of messages by value, for a thread's stack run short: [How it works](README.md#how-it-works)), `missing_field` for a
[required](../../core/field_list-field/required.md) field not there, `limit_exceeded` without a place for data of 4 GiB
or more (protobuf's own messages stop at 2 GiB). A map's entry without its key is not an error: its key is the key
type's default (0, `false`, `""`), as protobuf reads an absent field, and one without its value has the value type's
default, a message an empty one, also behind a `tracked_ptr` (never a null pointer); a 32-bit key given in a wider
varint is its low 32 bits (a sint32 one then unzigzagged). A merge that fails leaves the message as far as it got: the fields before the
failing one set; a repeated field of messages by value held in a `vector`, a `deque` or a `list` holds its old elements
and the new ones before the failing element, one of pointers to messages held in a `vector` or a `deque` its old
elements, the new ones before the failing element, the failing element as far as it was read and the later ones null,
and one held in a set or an immutable sequence is left as it was; a repeated field of numbers, strings or bytes holds
its old elements and the new ones before the failing one, in every container but an immutable sequence, which is left as
it was; a fixed array given another count of elements than its length is as it was, one whose element is refused holds
the new elements before it, a failing message as far as it was read, and its old elements after it; a map that held
entries keeps them and the new entries before the failing one, an empty map stays empty. A message given twice in one
input is read once of the bytes of both, so a fixed array in it is given its elements twice, 2N of them, and refused;
two merges, one after the other, each replace them.
A merge whose old element of a repeated field, read back, is refused (a value form's setter, a type's `from_text`, a
string the program set to bytes that are not UTF-8, under the check, unknown fields the program set that do not read
back as such, a shape protobuf has no form for, messages nested past `max_depth` from the field's
place) fails before that field is touched: the field holds every old element, and the error is placed at the field's
first occurrence in the data, its words after the place and the path "old element K of the field, read back: " and the
refusal's own, K counted from 1. So does one whose old elements could not be read back for the stack left
(`depth_limit`) or for an element of 4 GiB or more (`limit_exceeded`) ([How it works](README.md#how-it-works)).
Messages by value in a `vector`, a `deque` or a `list` are read one at a time, each whole before it is added: a setter
of a mapper given element k sees the container holding the elements before it, what it erases of those stays erased,
what it adds stays before the elements read after, and the read goes on and adds every later element. Pointers to
messages in a `vector` or a `deque` are read by frames, each slot found by its index when it is read: a setter that
removes elements from the container ends the field there, the elements it removed are not read into, nor the rest of the
field's elements, and a setter must not rely on what the container holds while it is read. The object a pointer leads to is
held while its message is read where the program's code may run in the call (a mapper given, or a type the message
reaches with a setter, a value form, a text type of the program's, a `describe` run on each object, a container of the
program's own, a set or a map under the program's hash or order, a oneof, a tuple, a json value or any other type the
reader does not look into), and not held where none can ([How it works](README.md#how-it-works)).

What decode and merge do not catch: a constructor, a move or a destructor of a described type that changes the value
being read (lets go of, moves or erases any part of it, through a global or another way into it). What then happens is
not defined. Core counts no such member as the program's code, and the reader runs them unwatched on three roads: the
object a pointer leads to where no hold is taken (above), the message a merge (3–4, 7–8) reads into, which the reader
never holds, and a message held by value in a container's element or in an optional, whose place is found again only
after code the reader counts. This stands while core gives no answer on a type's special members; with one (whether
they are the compiler's own), the reader would take the hold for a type whose members are the program's and find such a
place again after them (DESIGN 1609).

## Complexity

Linear in the size of the data and in the fields of each message (a field number found by a search logarithmic in a
type's fields, or from the type's second message in a call, below 1024 and where its numbers are compact, in a table);
a message whose fields come out of their type's order is walked twice. Once or twice a call for each message type the
data gives (twice where the type is met at a second place), its numbers are put in order by an insertion sort:
linear in its fields where they are described in ascending numbers, quadratic where in descending ones (a type of 1000
fields so described costs about 6 million instructions a call); and the call's type is looked at once, at its first
pointer, at most 16 of its message types. Besides what the message holds, 4 bytes for each field the data gives, up to
48 for each distinct key of a map, the numbers of each type read (12 bytes a number, and a table of at most 12 KB), and the walk's own share
of each level of nesting, on the heap ([How it works](README.md#how-it-works)).

## Exceptions

- What the description throws.
- (3–4, 7–8) What [encode](encode.md) throws writing the elements a repeated field already holds, which a merge
  writes to the wire format again before it reads the new ones: `invalid_argument` for messages nested deeper than
  128, or too deep for the thread's stack in a set, a map or a list.
- `logic_error`, "protobuf::decode: … gone", when the program's code (a setter, a value form, a type's `from_text`, a
  `describe` run on each object, a container of the program's own, a key's `from_text`) empties the `optional` or
  switches the oneof that holds a value being read, at any level above it: nothing is written into what it destroyed,
  a container core fills included, but for the limits of core's [How it works](README.md#how-it-works) names, and a
  merge leaves the message as far as it got.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct person {
    string name;
    int32_t id = 0;
    vector<string> emails;
    vector<byte> unknown_fields;

    void describe(field_list& f) {
        f.add("name", name).number(1);
        f.add("id", id).number(2);
        f.add("emails", emails).number(3);
        f.keep_unknown(unknown_fields);
    }
};

int main() {
    auto wire = encoding::hex::decode("0a03416c611a01611a0162").value();
    auto p = encoding::protobuf::decode<person>(wire).value();
    println("{} {}", p.name, p.emails.size());
    encoding::protobuf::merge(p, encoding::hex::decode("10091a0163").value()).value();
    println("{} {} {}", p.name, p.id, p.emails.size());
    println(encoding::protobuf::decode<person>(encoding::hex::decode("0a05416c").value()).error().message());
}
```

Output:

```text
Ala 2
Ala 9 3
offset 0: a length past the end of the message
```

## See also

- [encode](encode.md)
- [sgcl::encoding::protobuf](README.md)
