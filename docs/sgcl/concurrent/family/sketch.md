[sgcl](../../README.md) › [concurrent](../README.md) › [family](README.md)

# sgcl::concurrent::family::sketch

```cpp
#include <sgcl/concurrent/family.h>   // or <sgcl/concurrent.h>

namespace sgcl::concurrent::family {
    struct sketch;  // add(uint64_t), add(string_view), add(span<const byte>), merge(s), clear(), clone() -> T,
                    // to_bytes() -> vector<byte>, static from_bytes(bytes) -> expected<T, concurrent::error>
}
```

The family of the sketches of a stream of keys many threads add to at once: whatever takes a key as a number, a text
or bytes, merges another sketch of its shape, is saved to bytes and read back from them, and declares the family in
one line. Its members are the three of the module, each a handle, one word that copies share:
[bloom_filter](../bloom_filter/README.md), whether a key was added,
[count_min_sketch](../count_min_sketch/README.md), how often, and [hyperloglog](../hyperloglog/README.md), how many
distinct keys. What a sketch answers (`contains`, `estimate`) is its own. The family has no kind: every sketch takes
the same keys, hashed by the same XXH3 in every process. The family is static: a function over it takes the full
class and calls its operations through its own type.

## Contract

What a function over `req::declares<concurrent::family::sketch> auto&` may call, on an object it may change.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `add(key)` | `add(uint64_t)`, `add(string_view)`, `add(span<const byte>)` | the key added: a number by its eight bytes, little-endian, a text by its characters, bytes as they are, read during the call and not kept; the text `"ann"` and the bytes `a n n` one key | required, all three | constant: one hash and the sketch's words, counters or register |
| `merge(s)` | `merge(const T&)` | the union with a sketch of the same type and shape; `invalid_argument` for another shape | required | linear in the sketch's size |
| `clear()` | `clear()` | every key forgotten | required | linear in the sketch's size |
| `clone()` | `clone() const`, exactly `T` | a sketch of its own with the same data; a copy of the handle shares it instead | required | linear in the sketch's size |
| `to_bytes()` | `to_bytes() const`, exactly `vector<byte>` | the sketch in its format, read alike by another program | required | linear in the sketch's size |
| `from_bytes(bytes)` | `static from_bytes(const slice<const byte>&)`, exactly `expected<T, concurrent::error>` | a sketch from its bytes, every field checked before anything is allocated; the [error](../error/README.md) of bytes that are not one | required | linear in the bytes |

The contract asks for no `noexcept`; the library's sketches make the adds, `clear` and `from_bytes` `noexcept`.

The bytes of a key are read, not kept, so the contract asks for them as a `span<const byte>`, the form that reads
bytes, and a call through the family passes a span: a sketch whose only form of bytes is
`add(const slice<const byte>&)` does not meet the contract, since a span does not convert to a slice (a slice holds
its owner, a span has none). `from_bytes` keeps its `const slice<const byte>&`.

`add` with a count of the count-min sketch, the answer of a bloom filter's `add` whether the key was new, the
shapes' constructors and the estimates are each class's own, not the family's.

## Implications

`sketch` implies nothing and is implied by nothing.

## Provider

None. Bits, counters and registers share no body, and every member gives the operations itself.

## Value

None. Nothing in the library keeps a sketch whose type it does not know: a key is added one at a time, and a sketch
is a handle a program keeps by its type, or in an [atomic](../../core/atomic-handle/README.md) to replace it whole.

## The form of a function

- A function over any sketch takes the full class, `req::declares<concurrent::family::sketch> auto&` where it adds,
  merges or clears, `const req::declares<concurrent::family::sketch> auto&` where it clones or saves; the class's own
  member runs, a static call, and nothing is made at the call.
- A function that names the class twice — two sketches of one type to merge, `S::from_bytes` — writes
  `template<class S> requires req::declares<S, concurrent::family::sketch>`.
- A test checks membership with `static_assert(req::declares<T, concurrent::family::sketch>)`, and its negation for
  a type outside the family: a [counter](../counter/README.md), a class of the program with the members and no line,
  a class with the line whose bytes' form is a slice and not a span.

## A class of the program

A class joins by the line, `using families = sgcl::families<concurrent::family::sketch>;`, and the members of the
contract's shape, its own type the `T` of `merge`, `clone` and `from_bytes`; no provider is needed. Its form of bytes
is `add(span<const byte>)`, beside `add(uint64_t)` and `add(string_view)`; a class with the line and only
`add(const slice<const byte>&)` is refused where it is passed, the error saying that the family's contract is not
met. Every function of the form above takes a class that meets it. A class derived from a member inherits its line;
its `clone` and `from_bytes` give the base, so it meets the contract only where it gives its own.

## Satisfied by

- [bloom_filter](../bloom_filter/README.md), [count_min_sketch](../count_min_sketch/README.md),
  [hyperloglog](../hyperloglog/README.md);
- a class with the line and the contract.

Not by a [counter](../counter/README.md), an exact count without keys, nor by a
[copy_on_write](../copy_on_write/README.md), a value replaced whole, nor by a class with the same members and no
line, nor by a class with the line that takes bytes only as a `slice`.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// A sketch of the program: how many keys were added, in eight bytes
class tally {
public:
    using families = sgcl::families<concurrent::family::sketch>;

    void add(uint64_t) { ++_count; }
    void add(string_view) { ++_count; }
    void add(span<const byte>) { ++_count; }
    void merge(const tally& other) { _count += other._count; }
    void clear() { _count = 0; }
    tally clone() const { return *this; }
    uint64_t count() const { return _count; }

    vector<byte> to_bytes() const {
        vector<byte> bytes;
        for (int i : range(8)) {
            bytes.push_back(byte(_count >> (8 * i)));
        }
        return bytes;
    }

    static expected<tally, concurrent::error> from_bytes(const slice<const byte>& bytes) {
        if (bytes.size() != 8) {
            return unexpected(concurrent::error("a tally is eight bytes", bytes.size()));
        }
        tally t;
        for (int i : range(8)) {
            t._count |= uint64_t(bytes[i]) << (8 * i);
        }
        return t;
    }

private:
    uint64_t _count = 0;
};

// Any sketch: saved and read back, the same bytes
template<class S> requires req::declares<S, concurrent::family::sketch>
bool round_trips(const S& s) {
    vector<byte> bytes = s.to_bytes();
    auto back = S::from_bytes(bytes);
    return back && back->to_bytes() == bytes;
}

// Any sketch: the keys of two days, merged into a copy of the first
template<class S> requires req::declares<S, concurrent::family::sketch>
S both_days(const S& monday, const S& tuesday) {
    S week = monday.clone();
    week.merge(tuesday);
    return week;
}

int main() {
    concurrent::hyperloglog mon(12), tue(12);
    for (int i : range(1000)) {
        mon.add(i);
        tue.add(i + 500);
    }
    println("about {:.0f} distinct users", both_days(mon, tue).estimate());

    concurrent::bloom_filter a(100), b(100);
    a.add("ada");
    b.add("alan");
    println("{} {} {}", both_days(a, b).contains("alan"), round_trips(a), round_trips(mon));

    tally visits, more;
    visits.add("/");
    vector<byte> key = {byte(1), byte(2)};
    more.add(key);
    more.add(7);
    println("{} visits, {}", both_days(visits, more).count(), round_trips(more));
    println("{} {}", req::declares<tally, concurrent::family::sketch>,
            req::declares<concurrent::counter, concurrent::family::sketch>);
}
```

Output:

```text
about 1506 distinct users
true true true
3 visits, true
true false
```

## See also

- [The families of concurrent](README.md)
- [bloom_filter](../bloom_filter/README.md), [count_min_sketch](../count_min_sketch/README.md),
  [hyperloglog](../hyperloglog/README.md): the members
- [atomic](../../core/atomic-handle/README.md): a sketch replaced whole, by its word
- [req::declares](../../core/req/declares.md)
