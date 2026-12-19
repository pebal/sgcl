[sgcl](../../README.md) › [txt](../README.md) › [stencil](README.md)

# sgcl::txt::stencil::render

```cpp
string render(const value& data) const;                                          // (1)
expected<string, stencil_error> render(const value& data,                        // (2)
                                       const stencil_options& options) const;
template<class T>
string render(const T& data, const mapper_view<T>& view) const;                  // (3)
```

1. Writes the page of `data`, unbounded: the render of a template the program wrote, which is code. Its calls of
   templates (`{{ template }}`) stop at the default depth and at the bound of the blocks they hold open (a call past
   either writes nothing), and after 2^24 calls the page ends ([stencil_options](../stencil_options.md#how-it-works)).
2. The same within the limits of `options` ([stencil_options](../stencil_options.md)), for a template read from
   outside the program, whose words can ask for far more page than they are long: a render that would pass
   `max_output` bytes or `max_steps` steps, or call templates past `max_depth` or the bound of open blocks, stops
   there and answers a [stencil_error](../stencil_error/README.md) saying which, without making the rest of the
   page. The page within them is the page (1) writes.
3. Writes the page of a value of the program through a [view](../../core/mapper_view/README.md) of its type
   (`mapper_view<T>()` for its default view, `describe`): a record a mapping of the view's readable entries, a
   computed one by its getter, its containers lists and its maps mappings, a record of one value its value form;
   made into a [value](../value/README.md) first, then written as (1) writes one; a level deeper than 64, or one
   where the stack the thread has left is under the library's reserve, is nothing there (the
   [class's page](README.md) says how deep a small stack holds). The program's code the walk runs
   (a getter, a value form, a text form, a `describe`) may change the value: an element added or erased between two
   elements of a vector, a deque or a fixed array is seen or passed over, an entry a map of the library's loses before
   it is read is passed over and one it gains is not written, and a change of what holds the element being read (its
   vector grown or shifted, its entry erased from such a map, its optional emptied, its variant given another
   alternative), or of a hashed set's or another hashed map's count while it is walked, throws before the element is
   read again.

- (1–3) The walk is a program counter over the steps, `.` the root of `data` to begin with, each run of literal text
  copied out of the source whole and each field written by [format](../format.md)'s writers. A name the data does
  not carry writes nothing, a value put inside itself is `...` where it would be written inside itself (in (3) a
  record of the program reached again on the way down to it, through a pointer or a getter's reference, is the
  mapping being made for it, so a ring of the program's records is such a value), and a field
  whose type letter the value does not take is written without it: nothing in the data stops a page.

## How it works

A page that fits the kilobyte of room kept on the stack is written once, and allocates nothing but the string handed
back. A longer one **grows the room** rather than being written twice: after each step that writes, the walk asks
whether that step ran off the end, and when it did it takes twice as much room, carries over what stood before the
step and writes that one step again ([growing_sink](../growing_sink/README.md)) — never the page; a page of a hundred
kilobytes is one walk and seven doublings, not two walks. So a function of the pipeline may be called twice for one
field, and must be pure ([stencil_function](../stencil_function.md)).

A render allocates for its own bookkeeping **not at all** while the blocks nest no deeper than four and the template
defines no templates, which is nearly every template: the parser counts how deep they go and the walk keeps its
frames, its dots and its owned values on the stack. Past that, and in a template that defines templates, the three
are vectors, which the calls grow up to the bound of open blocks.

(3) makes the value in one walk over the program's value, on the calling thread. Elements that run none of the
program's code (numbers, truths, the library's strings, enums without a view, and records of such fields, each read
by its place, described once and written by their fields) are read inside the container's own iteration with no
check, as before; a map's values so only under keys of the library's kinds. Any other element of a vector, a deque or a fixed array is read by index, the count and the
first element's place read again before each, and the walk notes, on its stack, each element it stands in (up to
sixteen without allocating); after the program's code ran, and only then, it looks at each holder on its way, the
outermost first. The records on the way down are noted the same way, a node on the stack each, and a record met again
on its own way is the mapping made for it: a ring of the program's records costs what is written, not 2^64 paths. A
getter's, a value form's or a representation's value that is not plain is walked where it lies when the getter made it
(a value of its own call, nothing of the program reaching it), with no copy. When the getter returns a reference to a
place the program keeps, the place is looked at first (a record on the way is the mapping above), then the getter is
called once more and its value copied by its type's copy constructor into one managed object the walk holds, and
walked there, so a getter returning a reference into the record's own vector or optional is read from the copy. The
copy costs that object and what the type's copy makes: a reference to a container copies the container and each of
its elements, a reference to a record what its members copy. The copy is left to the collector, whose sweep destroys
it later, on the collector's thread: the destructor of the program's type runs there, under the rules of a destructor
the collector runs ([the rules of core](../../core/README.md#the-rules), rule 5: its `tracked_ptr` members read only
through `if_alive()`, nothing thrown). Where the value cannot be copied, the getter's own place is walked. A map of the library's (`map`, `sorted_map` and
their kin) whose values or keys run the program's code, under a key that is a string, an integer, a truth or a text
type, is walked in its own order with each entry's node held: the nodes gathered first, 40 bytes an entry of plain
memory and a word an entry of managed memory, reserved once a map, and the keys' texts copied (a text type's made by
its `to_text`, the program's code, each entry asked first whether it is still in the map), all freed when the render
returns; then each entry asked again before it is read: one erased meanwhile is passed over, one added is not
written, one given another key (its node taken out, its key changed through the node handle and put back) is passed
over as erased and added again, and the entry being read, erased by the program's code, throws before it is read
again. A text type's key is not read again: its text is the one made when the keys were gathered. A list's, a set's or any other map's
elements are read inside its own iteration, which the walk leaves before it steps on when a holder above moved or a
hashed container's count changed. The limits no walk can see, because the container's own iteration decides them:
an element of a list or a set of the program's own type, or an entry of a map walked inside its own iteration (a map
of the program's own type, a key of a type with a JSON form), erased by its own code while it is read (a container of
std holds plain values, which run none of the program's code); an erase followed by
an insert that leaves a vector's count and first element where they were (the element then read is the one now
there); the program's own sequence type whose `begin()`, `size()` or iterator changes what holds it; and a getter
returning a reference to an object that cannot be copied, below a holder the walk does not note (an element of the
record's own vector, the value of its optional): it is read across the program's code. Lifting the first takes
core's iteration of a list, a set or such a map handing each element's node to the walk.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the values: `.` at the top of the page, and `$` everywhere |
| `options` | (2) the most bytes of the page and the most steps walked |
| `view` | (3) the view the value is read through |

## Return value

- (1), (3) The page.
- (2) The page, or a [stencil_error](../stencil_error/README.md) whose message is `the page is longer than
  max_output`, `the render took more steps than max_steps`, `templates called inside one another deeper than
  max_depth` or `templates called inside one another holding more open blocks than 4 a step of the program and
  8192`; its offset is 0 and its line and column 1, the limit being the whole render's and not a place in the
  source.

## Complexity

Linear in the steps walked — the steps of every block once for each element it walks — and in the length of the
page, plus what the functions of the pipeline cost; (2) walks at most `max_steps` steps and makes at most
`max_output` bytes of page and the one step that passes it (the room may be up to twice `max_output` when it last
doubled).

## Exceptions

- `length_error` when the page passes 4 GiB, the most a string holds; for (2) only where `max_output` allows such a
  page.
- (3) `logic_error` when the program's code the walk runs changed what holds the element being read, or a holder
  above it: a vector or a deque grown or shifted (its count or its first element's place changed), the entry being
  read erased from a map of the library's walked with its nodes held, an optional emptied, a variant given another
  alternative; or a hashed set's or another hashed map's count while it is walked. No page is returned and the
  element is not read again.
- What a function of the pipeline throws; (3) what the program's code the walk runs throws.

## Example

A value built from braces, which read as data:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::value data = txt::object{
        {"user",   txt::object{{"name", "Ada"}, {"admin", true}}},
        {"scores", txt::list{91.5, 88.0}},
        {"tags",   {"one", "two"}},  // a list inside a mapping needs no type named
        {"count",  7},
    };
    txt::stencil t("{{ user.name }}{{ if user.admin }} (admin){{ end }}: {{ scores }}, "
                   "{{ tags:n }}, {{ count }}");
    println("{}", t.render(data));
    return 0;
}
```

Output:

```text
Ada (admin): [91.5, 88], "one", "two", 7
```

A walk over a mapping, in the order it was written:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::value data = txt::object{{"m", txt::object{{"b", 2}, {"a", 1}}}};
    println("{}", txt::stencil("{{ range m }}{{ .key }}={{ .value }} {{ end }}").render(data));
    return 0;
}
```

Output:

```text
b=2 a=1 
```

A template read from outside, within limits:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto t = txt::stencil::parse("{{ range xs }}{{ range $.xs }}[{{ . }}]{{ end }}{{ end }}");
    if (!t) {
        println("{}", t.error().message());
        return 1;
    }
    txt::value data = txt::object{{"xs", txt::list{1, 2}}};
    for (size_t most : {100, 10}) {
        auto page = t->render(data, txt::stencil_options{.max_output = most});
        println("{}", page ? *page : page.error().message());
    }
    return 0;
}
```

Output:

```text
[1][2][1][2]
the page is longer than max_output
```

A value of the program through a view of its type: what the view leaves out is not there to write, and a
computed entry is a field like the others:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

struct user {
    string name;
    string password_hash;
    int age = 0;
};

int main() {
    auto view = mapper_view<user>({{"name", &user::name},
                                   {"adult", [](const user& u) { return u.age >= 18; }}});
    user ada{"Ada", "$argon2id$v=19$", 36};
    txt::stencil t("{{ name }}{{ if adult }} (adult){{ end }}{{ password_hash }}");
    println("{}", t.render(ada, view));
    return 0;
}
```

Output:

```text
Ada (adult)
```

## See also

- [mapper_view](../../core/mapper_view/README.md): the view of (3)
- [render_to](render_to.md): into memory the caller lends
- [stencil_options](../stencil_options.md): the limits of (2)
- [value](../value/README.md): the data
- [sgcl::txt::stencil](README.md)
