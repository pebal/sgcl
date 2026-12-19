[sgcl](../../README.md) › [txt](../README.md) › [regex_set](README.md)

# sgcl::txt::regex_set::compile

```cpp
static expected<regex_set, regex_error> compile(const req::declares<family::elements<string>> auto& patterns) noexcept;    // (1)
template<class B, class E> requires req::declares<B, family::elements<string>>
static expected<regex_set, regex_error> compile(const expected<B, E>& patterns);                                           // (2)
static expected<regex_set, regex_error> compile(span<const string> patterns) noexcept;                                     // (3)
static expected<regex_set, regex_error> compile(std::initializer_list<string> patterns) noexcept;                          // (4)
```

A set of patterns the program has only where it runs: from a configuration, a file, the user. Each is compiled as
[regex::compile](../regex/compile.md) compiles it; the first that is not a pattern ends the compilation with its
reason, the message naming its index (`sgcl::txt::regex_set: pattern 2: …`) and the offset its byte. The programs of
all the patterns together are held to sixteen times a regex's limit, 320 000 instructions, a class counted by its
bytes, 16 to an instruction; a pattern past what is left of it is refused before any of its program is written.

1. The patterns of a container that keeps strings with their owner: a [vector](../../core/vector/README.md), a
   [dynamic_array](../../core/dynamic_array/README.md), a [slice](../../core/slice/README.md), or a class of the
   program's that declares [family::elements\<string\>](../../core/family/elements.md).
2. An [expected](../../core/expected/README.md) of such a container, passed whole (an `expected<vector<string>, E>`),
   taken as its value: copied as the container of (1) is, with no `*` at the call; without a value,
   `bad_expected_access<E>` with the error's message.
3. Any other contiguous strings, an array on the stack.
4. A list written in the call, `compile({"^/users/", "^/orders/"})`.

- (1–4) The patterns are copied into the set (a string a word, no character copied), so the container may change
  afterwards.

## How it works

Each pattern is compiled to a program of its own, then the programs are joined into the set's one, which is made at its
exact size at once, with 4 bytes an instruction for the pattern it belongs to. While it compiles the set holds the
patterns' programs and the joined one together, about 2.25 times the programs' size, 16 bytes an instruction: 11.5 MB
for sixteen patterns at a regex's limit. The patterns' programs are plain memory of the call's own, given back before it
returns; the joined program and the owners are managed memory, which the set keeps and the collector's trigger counts,
each asked for at its exact size and given as the collector's size class or 64 KB pages that hold it (up to twice its
bytes just past a class's edge, about its bytes for programs of many pages). A pattern asked alone is cheaper with
[regex::compile](../regex/compile.md).

## Parameters

| Parameter | Description |
|---|---|
| `patterns` | the patterns, in the order their indices number them |

## Return value

The set, or the [regex_error](../regex_error/README.md) of the first pattern refused.

## Complexity

Linear in the length of the patterns.

## Exceptions

- (1), (3–4) None.
- (2) `bad_expected_access<E>` with the error's message when `patterns` holds no value.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    vector<string> routes = {"^/users/\\d+$", "^/orders/"};
    auto rules = txt::regex_set::compile(routes);
    routes.clear();
    println("{} {}", rules->matches("/users/42"), rules->pattern(1));
    auto bad = txt::regex_set::compile({"a", "b(", "c"});
    println("{} {}", bad.error().message(), bad.error().offset());
}
```

Output:

```text
[0] ^/orders/
sgcl::txt::regex_set: pattern 1: a '(' with no ')' after it (at byte 1 of the pattern) 1
```

## See also

- [(constructor)](regex_set.md): literal patterns
- [regex::compile](../regex/compile.md): one pattern
- [sgcl::txt::regex_set](README.md)
