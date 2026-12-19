//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// src/net/s3/detail/store.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/file.h>
#include <src/net/s3/detail/store.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace sgcl::inline v1::net::s3::detail {
    struct StoreState {
        // The blobs' tree made with its header, so that no insertion under
        // the lock makes it (RULES 3.8; blob_finish publishes a node made
        // before the lock)
        StoreState() {
            blobs.emplace(std::string(), nullptr);
            blobs.clear();   // the header stays
        }

        std::mutex lock;   // a destructor of the sweep takes it: nothing under it allocates managed memory (store.h: StoreLockName)
        bool memory = true;
        std::string root;   // plain: a name (the store's root directory) (DESIGN 886)
        std::map<std::string, BucketPlain> buckets;   // plain: the store's index of buckets, keys and versions: the data the server serves, one store a server, kept for its life, never let go of with work in flight; a bucket BucketPlain's 136 B (with its table of the uploads' keys, a row 64 B while a key has an upload: S3UploadShares.AKeysRowMemory), a version Version's 488 B, a key's map node about 80 B, and their strings past the inline room (the key, the ETag, the version id, metadata) (DESIGN 886, review D7)
        sorted_map<std::string, tracked_ptr<MemBlob>> blobs;   // memory mode, by name
        // The salt of the SSE-C keys' HMACs (customer_hmac): public, as a
        // salt is (it is kept in the root's file "salt"), not a secret
        std::array<unsigned char, 32> salt{};
        std::atomic<uint32_t> sequence = {0};
    };
}
namespace sgcl::inline v1::net::s3::detail {
    struct ObjectReaderState {
        tracked_ptr<StoreState> store;
        std::vector<Segment> segments;   // plain: the version's segments, a name and two numbers a segment (DESIGN 886)
        bool encrypted = false;
        // The data key, a secret (RULES 3.17): reset (zeroed) once the last
        // byte is given or a read of an encrypted block fails, by the sweep's
        // destructor for a reader dropped before
        optional<crypto::secret<32>> key;
        uint64_t pos = 0;            // in the version's plaintext
        uint64_t end = 0;            // one past the last byte to give
        size_t seg = SIZE_MAX;       // the segment whose file is open
        uint64_t seg_start = 0;
        optional<io::file> file;
        tracked_ptr<MemBlob> mem;    // memory mode: the segment's blob, kept while it is read
        int64_t cached_block = -1;   // encrypted: the block decrypted into plain
        std::string plain;   // plain: one decrypted block, at most SseBlock (64 KB) (DESIGN 886)
    };
}
