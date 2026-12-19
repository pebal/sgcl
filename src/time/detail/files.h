//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/aliases.h>

#include <cerrno>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

// What the zones read of the file system: a small file whole, the target
// of a link, the names under a directory. On the thread that asks and at
// once — a zone is read once for the program and is some kilobytes — with
// nothing of io's streams, tasks or reactor in the way, so that the time
// of day does not depend on how io waits.
namespace sgcl::inline v1::time::detail {
    struct FileBytes {
        std::string bytes;
        int error = 0;          // errno of what failed, 0 when nothing did
    };

    // The whole file, when it is a regular file of at most `cap` bytes: a
    // TZ variable may name any path, /dev/zero or a directory included,
    // and reading one of those must end
    SGCL_API FileBytes read_small_file(const std::string& path, size_t cap = size_t(1) << 20) noexcept;

    // Whether a file starts with these bytes, reading no more of it
    SGCL_API bool starts_with(const std::string& path, std::string_view head) noexcept;

    // The error of a read as a sentence: "No such file or directory"
    SGCL_INLINE_HOT std::string error_text(int error) noexcept {
        return std::system_category().message(error);
    }

    // What a symbolic link points at, nothing when the path is not one
    SGCL_INLINE_HOT optional<std::string> link_target(const std::string& path) noexcept {
        std::error_code ec;
        auto target = std::filesystem::read_symlink(path, ec);
        if (ec) {
            return nullopt;
        }
        return target.string();
    }

    // The files under a directory, as paths relative to it, in no order,
    // the directories named in `skip` at the top left out; a directory
    // that is a link is not followed
    SGCL_API std::vector<std::string> files_under(const std::string& root, const std::vector<std::string>& skip) noexcept;
}
