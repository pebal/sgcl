//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The hash module (namespace sgcl::hash): checksums and hashes that are not
// cryptographic, Go's hash/crc32, hash/crc64, hash/adler32, hash/fnv and
// hash/maphash, and XXH3, XXH32, XXH64, SipHash-2-4, MurmurHash3 and any CRC
// of the Rocksoft model (crc, crc_model); consistent hashing (jump,
// rendezvous, ring).
// Every algorithm is one type with the same methods: a member of
// hash::family::hasher (family.h), the shared forms from mixin/hasher.h;
// rendezvous and ring are hash::family::consistent_hash.
// README: docs/sgcl/hash/README.md
#pragma once

// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/hash/adler32.h>
#include <sgcl/hash/consistent.h>
#include <sgcl/hash/crc.h>
#include <sgcl/hash/crc32.h>
#include <sgcl/hash/crc64.h>
#include <sgcl/hash/family.h>
#include <sgcl/hash/fnv.h>
#include <sgcl/hash/maphash.h>
#include <sgcl/hash/mixin/hasher.h>
#include <sgcl/hash/murmur3.h>
#include <sgcl/hash/siphash.h>
#include <sgcl/hash/xxh3.h>
#include <sgcl/hash/xxhash.h>
// IWYU pragma: end_exports
