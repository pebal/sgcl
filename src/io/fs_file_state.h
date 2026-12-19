//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of io::fs_file
// (sgcl/io/fs_file.h) and its kinds — a file of the disk (dir_fs), a node of
// a tree in memory (memory_fs), the bytes of a file system without
// open_file. Virtual (DESIGN 625; the owner's rule of 2026-10-18: a table of
// functions made by hand is what a vtable is): each kind its own state.
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/io/virtual_fs.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::io::detail {
    struct FsFileState {
        explicit FsFileState(const string& n) noexcept
        : name(n) {
        }

        virtual ~FsFileState() = default;

        virtual expected<size_t, error> read_at(span<byte> buffer, uint64_t offset) = 0;

        virtual expected<size_t, error> write_at(span<const byte> data, uint64_t offset) = 0;

        // The blocking calls on the pool (a file of the disk); a tree in
        // memory answers at once
        virtual async::task<expected<size_t, error>> async_read_at(slice<byte> buffer, uint64_t offset) noexcept;

        virtual async::task<expected<size_t, error>> async_write_at(slice<const byte> data, uint64_t offset) noexcept;

        virtual expected<file_info, error> stat() = 0;

        virtual expected<void, error> set_info(const info_change& c) = 0;

        virtual expected<void, error> sync() = 0;

        virtual expected<void, error> close() = 0;

        string name;   // the name in the tree, for the errors
    };

    // A file of the disk: an io::file over the descriptor dir_fs opened
    struct DiskFsFile final : FsFileState {
        DiskFsFile(io::file f, const string& n, bool append) noexcept
        : FsFileState(n)
        , file(std::move(f))
        , append(append) {
        }

        expected<size_t, error> read_at(span<byte> buffer, uint64_t offset) override;

        expected<size_t, error> write_at(span<const byte> data, uint64_t offset) override;

        async::task<expected<size_t, error>> async_read_at(slice<byte> buffer, uint64_t offset) noexcept override;

        async::task<expected<size_t, error>> async_write_at(slice<const byte> data, uint64_t offset) noexcept override;

        expected<file_info, error> stat() override;

        expected<void, error> set_info(const info_change& c) override;

        expected<void, error> sync() override;

        expected<void, error> close() override;

        io::file file;
        const bool append;   // a write at the end (pwrite ignores O_APPEND on macOS): write(2)
    };

    // A node of a tree in memory, read and written under the tree's lock;
    // the node's bytes copied once when a reader of open() holds them
    // (MemoryNode::shared), so that the reader keeps what it opened
    struct MemoryFsFile final : FsFileState {
        MemoryFsFile(tracked_ptr<MemoryTree> t, tracked_ptr<MemoryNode> n, const string& name, const open_mode& m) noexcept
        : FsFileState(name)
        , tree(std::move(t))
        , node(std::move(n))
        , readable(m.read)
        , writable(m.write || m.append)
        , append(m.append) {
        }

        expected<size_t, error> read_at(span<byte> buffer, uint64_t offset) override;

        expected<size_t, error> write_at(span<const byte> data, uint64_t offset) override;

        expected<file_info, error> stat() override;

        expected<void, error> set_info(const info_change& c) override;

        expected<void, error> sync() override;

        expected<void, error> close() override;

        tracked_ptr<MemoryTree> tree;
        tracked_ptr<MemoryNode> node;
        const bool readable;
        const bool writable;
        const bool append;
        bool closed = false;   // under the tree's lock
    };

    // The bytes of a file of a file system without open_file, read only
    struct BytesFsFile final : FsFileState {
        BytesFsFile(vector<byte> b, const string& n) noexcept
        : FsFileState(n)
        , bytes(std::move(b)) {
        }

        expected<size_t, error> read_at(span<byte> buffer, uint64_t offset) override;

        expected<size_t, error> write_at(span<const byte> data, uint64_t offset) override;

        expected<file_info, error> stat() override;

        expected<void, error> set_info(const info_change& c) override;

        expected<void, error> sync() override;

        expected<void, error> close() override;

        vector<byte> bytes;
        std::atomic<bool> closed = false;
    };

    // memory_fs's bookkeeping, the tree's lock held: a node's name taken
    // away (its last one: the node and its bytes — a file's, a link's
    // target — no longer counted, unless a handle still has it open — then
    // at its close)
    SGCL_API void memory_unlink(MemoryTree& t, MemoryNode& n) noexcept;

    // A file's bytes made `size` long (zeros added), within the tree's
    // limits: 0, EFBIG past max_file, ENOSPC past max_bytes; the bytes
    // copied first when a reader holds them
    SGCL_API int memory_resize(MemoryTree& t, MemoryNode& n, uint64_t size);

    // A change of a node's attributes (memory_fs's set_info and an open
    // file's), the tree's lock held: 0 or an errno value
    SGCL_API int memory_set(MemoryTree& t, MemoryNode& n, const info_change& c);
}
