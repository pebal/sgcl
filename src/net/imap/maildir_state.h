//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/imap/maildir.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/net/imap/backend.h>

#include <sgcl/net/imap/maildir.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <map>
#include <dirent.h>
#include <fcntl.h>
#include <sys/time.h>
#include <unistd.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace sgcl::inline v1::net::imap {
    namespace detail {
        // The folders' indexes kept between their uses (DESIGN 564 pt 3):
        // at most MdFolderCache that nobody holds, the least recently used
        // dropped past it (read again from the folder's files at its next
        // open); one a session or a call holds is never dropped, so a
        // folder has one index at a time. Each index plain memory of one
        // owner, the cache (DESIGN 666), lent to a call by an MdFolderHold
        inline constexpr size_t MdFolderCache = 64;

        struct MdCached {
            std::unique_ptr<MdFolder> folder;
            uint64_t used = 0;   // the cache's clock at its last use
        };

        struct MaildirState {
            std::string root;   // plain: a name (the store's root directory) (DESIGN 886)
            std::mutex m;
            // plain: the folders' cached indexes: at most MdFolderCache (64) that no call holds, past them only those calls hold (_folder's eviction); an index MdFolder's 248 B and 88 B a message (MdMessage) with its file name (DESIGN 886, review D7)
            std::map<std::string, MdCached> folders;   // by path
            // the indexes forgotten (a DELETE or RENAME of their folder) while a call held them: freed by their
            // last hold
            std::vector<std::unique_ptr<MdFolder>> forgotten;   // plain: the indexes of folders deleted or renamed while a call held them, freed by their last hold (DESIGN 886)
            uint64_t clock = 0;
            std::map<std::string, MdUser> users;   // plain: the users the program adds (add_user, set_quota), never a client: MdUser's 112 B and the name a user (DESIGN 886, review D7)
            Watchers watchers;
        };
    }
}
