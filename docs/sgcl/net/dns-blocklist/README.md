[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › blocklist

# sgcl::net::dns::blocklist

```cpp
#include <sgcl/net/dns_server.h>

namespace sgcl::net {
    struct dns {
        class blocklist;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::blocklist` is a set of names a [name_server](../dns-name_server/README.md) answers as blocked, with
their exceptions: what Pi-hole, AdGuard Home and NextDNS keep, in the forms the public lists come in. Immutable, so a
reload is a new list given to the server at once ([set_blocklist](../dns-name_server/set_blocklist.md)), the queries
in flight finishing with the old. A handle of one word: a copy shares the list. Response policy zones, the policy
written as a zone and fed by transfer, are the server's `policy_zones`.

## Rules

- The forms, a line each (mixed in one list is fine; `#` and `!` start a comment; `[Adblock Plus 2.0]` ignored):

  | Line | Blocks |
  |---|---|
  | `0.0.0.0 ads.example.com tracker.example.com` (an address, then names: a hosts file) | each name exactly |
  | `ads.example.com` (a list of names) | the name exactly |
  | `*.example.com` | every name under it, not itself |
  | `\|\|example.com^` (AdBlock's DNS rules) | the name and every name under it |
  | `@@\|\|example.com^` | an exception: the name and every name under it allowed |
  | `@@example.com` | an exception: the name exactly |

  A line of none of them — a rule with a modifier (`$important`), a regular expression, a cosmetic rule — is skipped
  and counted in [invalid](invalid.md). The lines every hosts file starts with (`localhost`, `broadcasthost`,
  `ip6-…`) are no entries.
- Names compared without case; a name outside ASCII taken through IDNA (UTS 46). An exception wins over every entry
  that would block the name.
- A blocked name is answered as the list's [action](../dns-blocklist-action.md) says: 0.0.0.0 and `::` for A and
  AAAA and NODATA for the other types (Pi-hole's default), or NXDOMAIN, or REFUSED; each with EDE 15 Blocked (RFC
  8914) and the entry's line as its text, the list's TTL. The text is the line's first 200 bytes at most, cut before
  a character that does not fit whole (the EXTRA-TEXT of RFC 8914 is UTF-8), so a longer line gives 197 to 200 bytes
  of it; [match](match.md) gives the whole line.
- A line is never cut and never skipped without a word: one the list cannot hold (below) is refused from the entry
  that would not fit on, and counted in [invalid](invalid.md).
- A list is a handle of one word, its list made by its constructor, so there is no empty list: a copy and a moved-from
  list are the same list, a move of the word being a copy. A list takes part in the atomics by its word
  ([atomic](../../core/atomic-handle/README.md)), compared by identity.

## How it works

The entries lie in one open-addressed table of a keyed hash and two arenas of bytes, one of the names in their wire
form and one of the lines [match](match.md) gives back, not an object each. A line is kept once, by its first entry,
whatever the number of its names: a hosts line of n names costs its own bytes once, and each name its entry (40
bytes), its slots in the table (8 to 16 bytes) and its wire name; an AdBlock line (`||x^`) or a hosts line of one name
costs the entry, its slots, its name and the line. While a list is read (in one pass over the text) the managed
memory allocated, the doublings of its vectors included, is about 290 bytes an entry of an AdBlock line or of a hosts
line's name of 23 to 28 characters, and about 200 bytes a name of a hosts line of many 9-character names; a made list
keeps less. The table and the arenas are managed memory, so a list let go of is counted by the collector's trigger:
400 lists of 5000 names each, let go of one after another, peak at 17 to 20 MB, where they peaked at 236 to 239 MB
while they were plain memory. A lookup hashes each suffix of the name, the name first: one probe per label, no
allocation. A list never changes once made, so a server reads the one in use with one atomic load while a new one is
loaded beside it, and the old one's memory goes when its last query is done; a blocked answer copies only the bytes
of the line its EDE carries, never the whole line.

Each arena holds at most 4 GiB − 1 bytes, since an entry keeps where its name and its line lie as offsets of 32 bits,
which keep the entry at 40 bytes. The bound is checked where an arena grows, once for a new name and once for a line's
first entry, never per byte: a load cannot know the total of its lines before it has read them. A line whose entry
would pass it is refused: that entry and the rest of the line are not added (its names before it stay), and the line
is counted in [invalid](invalid.md). Lifting the bound takes offsets of 64 bits, a larger entry for every name.

## Member types

| Type | Definition |
|---|---|
| [action](../dns-blocklist-action.md) | how a blocked name is answered |
| [options](../dns-blocklist-options.md) | the action and the TTL of a list |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](dns-blocklist.md) | a list that blocks nothing; a list of entries |
| [parse](parse.md) | a list of a text (static) |
| [load, async_load](load.md) | a list of files (static) |

#### Lookup

| Function | Description |
|---|---|
| [contains](contains.md) | whether a name is blocked |
| [match](match.md) | the entry that blocks a name |

#### Observers

| Function | Description |
|---|---|
| [size](size.md) | the entries that block |
| [exceptions](exceptions.md) | the entries that allow |
| [invalid](invalid.md) | the lines skipped |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | whether two handles share one list |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    auto b = net::dns::blocklist::parse(R"(
0.0.0.0 ads.example.com
||tracker.example.net^
@@||ok.tracker.example.net^
)");
    for (auto name : {"ads.example.com.", "cdn.tracker.example.net.", "ok.tracker.example.net.", "example.com."}) {
        println("{} {}", name, b.contains(name));
    }
}
```

Output:

```text
ads.example.com. true
cdn.tracker.example.net. true
ok.tracker.example.net. false
example.com. false
```

## See also

- [set_blocklist](../dns-name_server/set_blocklist.md): a list in use
- [name_server](../dns-name_server/README.md): `policy_zones`, response policy zones
