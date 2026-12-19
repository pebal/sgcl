[sgcl](../../README.md) › [hash](../README.md) › mixin

# sgcl::hash::mixin

```cpp
#include <sgcl/hash/mixin/hasher.h>   // namespace sgcl::hash::mixin; or <sgcl/hash.h>
```

The hashers of the library, here and in [crypto](../../crypto/README.md), form a family
([the families of hash](../family/README.md)): bytes in as they come, a result out at any time. A **mixin** of hash
is a **provider**: a base class a hasher names itself as the argument of
(`class crc32 : public mixin::hasher<crc32>`), which carries what every hasher has beside its own primitive, once —
the forms of `update` for text, the hash of data in one call, a stream read into the hasher, the hash of a file. It
is the pattern of the [mixins of core](../../core/mixin/README.md), of [io](../../io/mixin/README.md) and of
[encoding](../../encoding/mixin/README.md): a flat CRTP base, no virtual method, no state.

A provider declares nothing: the class lists its family in its own line,
`using families = sgcl::families<hash::family::hasher>;`, and that line, with the contract, is what a function asks
for ([req::declares](../../core/req/declares.md)). A class may derive the provider without the line, for its forms
alone: [kmac128 and kmac256](../../crypto/kmac128/README.md) do, and are no hashers. The family of the consistent
hashes, [consistent_hash](../family/consistent_hash.md), has no provider: its members share the shape of a call and
not a body.

## The rules

- A provider is a base of the class it names, `D`, reaches the class through `self()`, a cast of itself to `D`, and
  calls `D`'s members by name: [hasher](hasher/README.md) the class's `update(span<const byte>)` and
  `value()`, and its private one-shot `_of` where it has one.
- **The class's own method wins.** A class whose own form is better hides the provider's with a member of the same
  name, as C++ hides a base's name: its own `update` of bytes hides the provider's forms, which it names beside it
  with `using hasher::update;`, and [hmac](../../crypto/hmac/README.md)'s `of(data, key)` is its own.
- **The forms are inline over the class's own work** and add only the work of their own kind: an `update` of text
  nothing beside the call, `of` a hasher made on the stack or the class's one-shot, `copy_from` the reads of a
  stream, `of_file` the open and close of the file, the forms for a task a managed block and a frame. A call
  through a provider is a static call.
- **An empty base.** A hasher keeps its size, its layout and its manners: one of this module stays a plain value,
  trivially copyable.
- **Nothing taken by value.** The provider's default constructor is public and its copy constructor and assignment
  protected, so that a provider is never copied apart from its class.

## Mixins

| Mixin | Header | Description |
|---|---|---|
| [hasher](hasher/README.md) | `sgcl/hash/mixin/hasher.h` | the forms every hasher shares over its `update` of bytes: `update` of text, `of`, `copy_from`, `of_file` and their task forms; the provider of [family::hasher](../family/hasher.md) |

## Who derives what

| Class | Mixin | What it gives the class |
|---|---|---|
| the twenty hashers of hash ([crc32](../crc32/README.md) and the rest) | hasher | the `update` of text and of the other forms bytes come in, `of`, `copy_from`, `async_copy_from`; `of_file`, `async_of_file` where the class is made without arguments |
| the nineteen hashers of crypto ([sha256](../../crypto/sha256/README.md) and the rest) | hasher | the same; [hmac](../../crypto/hmac/README.md) and [aes_cmac](../../crypto/aes_cmac/README.md) have no `of_file`, being made with a key |
| [crypto::kmac128, kmac256](../../crypto/kmac128/README.md) | hasher | the `update` of text, `copy_from`, `async_copy_from`; no member of the family |

## See also

- [the families of hash](../family/README.md): the contracts, and what each class declares
- [the mixins of core](../../core/mixin/README.md): the same pattern for containers
- [sgcl::hash](../README.md)
- `tests/hash/families.cpp`: every member, the provider's form, its forms on a class of the program
