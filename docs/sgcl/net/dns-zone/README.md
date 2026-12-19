[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › zone

# sgcl::net::dns::zone

```cpp
#include <sgcl/net/dns_server.h>

namespace sgcl::net {
    struct dns {
        class zone;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::zone` is a zone (RFC 1034 §4.2): the [records](../dns-record/README.md) under one origin, down to
the cuts where it delegates, with the SOA at its apex — what a [name_server](../dns-name_server/README.md) answers
authoritatively for. Made of records, or read from a master file ([parse](parse.md), [load](load.md): RFC 1035 §5's
format with RFC 2308's `$TTL`, RFC 3597's generic data and BIND's `$GENERATE` and TTL units). Immutable: a change
makes a new version ([apply](apply.md)), so a server answers from a version whole while another replaces it, and a
transfer streams one. A handle of one word: a copy shares the version. Go's standard library has no zones; BIND's
`named-checkzone` makes the checks a zone is made with here.

## Rules

- The checks of a zone, each an error with the record (or the line) and the reason: every owner at or under the
  origin; one SOA, at the apex; a CNAME alone at its name and never at the apex; nothing under a DNAME; at a
  delegation (NS below the apex) only NS, DS and glue, and under it glue alone. An RRset's records of different
  TTLs take the lowest (RFC 2181 §5.2), a record given twice is one.
- A zone given no SOA gets one: `origin. 3600 SOA origin. hostmaster.origin. 1 3600 600 86400 3600`, a zone of local
  names.
- A name with nothing but names under it exists (an empty non-terminal, RFC 8020): asked for, it is NODATA, not
  NXDOMAIN.
- A lookup in a zone walks the name's labels from the origin down, one hash probe per label.
- A handle of one word: a copy shares the version, and a moved-from zone is the same zone, a move of the word being a
  copy. A zone takes part in the atomics by its word ([atomic](../../core/atomic-handle/README.md)), compared by
  identity: a zone reloaded while others read it.
- **The empty handle.** A default-constructed zone holds none (`!z`): `operator bool` and `==` work on it, and every
  other operation throws `std::logic_error` ("sgcl::net::dns::zone: an operation on an empty handle
  (default-constructed)") at the call. A zone is given to it by an assignment.
  [name_server::put_zone](../dns-name_server/put_zone.md) refuses one with `std::invalid_argument`.

## How it works

A version is made once and never changes: its names in canonical order (RFC 4034 §6.1), each with its RRsets, the
records' data, the NSEC3 chain of a zone signed with NSEC3, and an index of the lowercased names by a keyed hash.
They lie in a few managed vectors of the version's own, not in an object a name or a record: the names' bytes, the
names' entries, the RRsets of every name one after the other, the records' data back to back, the chain's hashes;
each vector is made once at its size, from counts taken before. A name that has records is kept once, in wire form
as first written, its case too; a name's entry is 16 bytes: the range of its name, the range of its RRsets, its
flags. Making it ([parse](parse.md), [load](load.md), the constructor, [apply](apply.md)) sorts the records once,
`O(n log n)` in the records, by a key of each record's owner made once (its labels below the origin from the right,
lowercased, compared as bytes: the canonical order), so no name is moved or compared label by label, and finds the
empty non-terminals in one pass over the sorted names. Until the version is built, a parse holds each record in 32
bytes: its owner a range of a managed buffer of the parse, stored once for a run of lines of one owner, and its data
a range of a plain buffer given back when the parse returns. A record of a short name costs about 230 bytes at the
peak of the build (about 105 of them the build's own plain memory, given back before it returns) and about 76 in the
version when every name has one record (its entry, its name, its RRset, its data's place and its share of the index);
a record given twice costs the version nothing, as the records kept are chosen before its data is reserved. A deep
name has an entry for itself and one for each of its
ancestors no other name has (an empty non-terminal), whose name is the end of the name below it, with no bytes of
its own: a name of 60 labels costs about 2.2 KB in the version and 600 bytes more at the build's peak, and as each
label takes at least a character and its dot, a text makes at most an entry per two of its bytes. A zone whose
records hold more than 4 GiB of data, or whose names more than 4 GiB, is refused. Reading it ([find](find.md), a
server's answer) takes no lock and copies nothing: one hash probe per label of the name below the origin, the name
compared with the version's bytes without regard to case. All of a version but its NSEC3 salt (at most 255 bytes)
is managed memory, so a version let go of is counted by the collector's trigger until its sweep; none of its vectors
holds a pointer, so the collector reads none of them, and a zone of 200 000 records held adds nothing measurable to a
full collection. Every operation reaches the version through the handle's one word, its test for an empty handle
one comparison of that word with null; the throw is a call out of line.

[apply](apply.md) never changes a version: it makes the next one whole, so its cost is the zone's, `O(n log n)`,
whatever the change; the records it removes are matched in one pass over the zone and a hash table of the removals,
never a search per removal. A program that changes a large zone often (a record at a time) does better with fewer,
larger changes, or with a zone of its own for what changes.

A master file is read in one pass over its text, a record's type found by a binary search of the type names
sorted when the library is compiled; `$GENERATE` makes at most 65536 records in a file and its
`$INCLUDE`s together, each new name a record needs above its owner counted as one more (65536 is BIND's limit of
records; counting the names too keeps a few bytes of deep names from making more entries than that;
[options](../dns-zone-options.md) lowers it: a line of 30 bytes may make the whole of it, at a build's peak some
200 B a record and 40 B a name above its owner, so a program reading a text from outside sets fewer), and
`$INCLUDE`s nest at most eight deep, 1024 files and 64 MB of their text in all.

## Member types

| Type | Definition |
|---|---|
| [changes](../dns-zone-changes.md) | what [apply](apply.md) changes: the records taken out, the records put in, the new serial |
| [options](../dns-zone-options.md) | how a master file is read: the records `$GENERATE` may make |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](dns-zone.md) | a zone of records; an empty handle |
| [parse](parse.md) | a zone of a master file's text (static) |
| [load, async_load](load.md) | a zone of a master file on disk (static) |

#### Observers

| Function | Description |
|---|---|
| [origin](origin.md) | the origin, absolute |
| [serial](serial.md) | the SOA's serial |
| [size](size.md) | the number of records |
| [records](records.md) | every record, in canonical order |
| [find](find.md) | the records of a name and a type |
| [to_string](to_string.md) | the zone as a master file |
| [operator bool](operator_bool.md) | whether the handle holds a zone |

#### New versions

| Function | Description |
|---|---|
| [apply](apply.md) | a new version with records taken out and put in, the serial raised |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | whether two handles hold the same version |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::zone z = net::dns::zone::parse(R"(
$ORIGIN example.test.
$TTL 300
@    SOA  ns1 hostmaster 2026100901 3600 600 86400 300
     NS   ns1
ns1  A    192.0.2.1
www  A    192.0.2.10
     AAAA 2001:db8::10
)").value();
    println("{} serial {}, {} records", z.origin(), z.serial(), z.size());
    for (auto& r : z.find("www", net::dns::type::aaaa)) {
        println("{}", r.to_string());
    }
}
```

Output:

```text
example.test. serial 2026100901, 5 records
www.example.test.	300	IN	AAAA	2001:db8::10
```

## See also

- [record](../dns-record/README.md): a record
- [name_server](../dns-name_server/README.md): what answers from zones
