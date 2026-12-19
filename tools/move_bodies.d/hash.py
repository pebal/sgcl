# The hash module's tables for tools/move_bodies.py (DESIGN 570/571)
# Moved although code that stays in a header calls them: the long input's
# kernels of xxh3 (the stripes, SSE2 and AVX2 among them, the scrambles,
# the merge: past 240 bytes, where a call is nothing next to the loop) and
# the secret derived from a seed; maphash's process seed, a function-local
# static: one per process, in the library. Kept: everything a short input
# runs through (the one-shot hashes, the streams' update and finish, the
# checksums, siphash, FNV), which the hash tables and the per-record
# checksums call per element.
FORCE_MOVE = {
    "sgcl/hash/detail/xxh3.h": ("xxh3_derive_secret", "xxh3_scramble_lanes", "xxh3_stripes_sse2", "xxh3_stripes_avx2",
                                "stripe", "scramble", "stripes", "merge"),
    "sgcl/hash/maphash.h": ("maphash_seed",),
}
KEEP = {}
EXTRA_INCLUDES = {}
PARENT = {}
# hidden states (DESIGN 571 point 2): rendezvous and ring (the nodes, the
# points: a pick is a loop over them or a search, made once per key)
HIDDEN = {
    "sgcl/hash/consistent.h": (("RendezvousState", "_s"), ("RingState", "_s")),
}
# The frozen layouts (DESIGN 571 point 3), the asserts written by
# tools/layout_asserts.py at the end of each header: LAYOUT_HANDLES (header,
# the type spelled in namespace sgcl[, "fields": its fields' offsets too]),
# the types whose layout the programs see (package C's EXC and value types)
LAYOUT_HANDLES = [
    ("sgcl/hash/adler32.h", "hash::adler32"),
    ("sgcl/hash/consistent.h", "hash::rendezvous"),
    ("sgcl/hash/consistent.h", "hash::ring"),
    ("sgcl/hash/crc.h", "hash::crc_model", "fields"),
    ("sgcl/hash/crc.h", "hash::crc"),
    ("sgcl/hash/crc32.h", "hash::crc32"),
    ("sgcl/hash/crc32.h", "hash::crc32c"),
    ("sgcl/hash/crc64.h", "hash::crc64"),
    ("sgcl/hash/crc64.h", "hash::crc64_iso"),
    ("sgcl/hash/fnv.h", "hash::fnv32"),
    ("sgcl/hash/fnv.h", "hash::fnv32a"),
    ("sgcl/hash/fnv.h", "hash::fnv64"),
    ("sgcl/hash/fnv.h", "hash::fnv64a"),
    ("sgcl/hash/fnv.h", "hash::fnv128"),
    ("sgcl/hash/fnv.h", "hash::fnv128a"),
    ("sgcl/hash/maphash.h", "hash::maphash"),
    ("sgcl/hash/murmur3.h", "hash::murmur3_32"),
    ("sgcl/hash/murmur3.h", "hash::murmur3_128"),
    ("sgcl/hash/siphash.h", "hash::siphash"),
    ("sgcl/hash/xxh3.h", "hash::xxh3_64"),
    ("sgcl/hash/xxh3.h", "hash::xxh3_128"),
    ("sgcl/hash/xxh3.h", "hash::detail::Xxh3Stream"),
    ("sgcl/hash/xxhash.h", "hash::xxh32"),
    ("sgcl/hash/xxhash.h", "hash::xxh64"),
]
