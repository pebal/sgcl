//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/decision.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/net/sftp/types.h>
#include <src/net/sftp/detail/tree.h>
#include <src/net/sftp/detail/protocol.h>
#include <sgcl/io/detail/beneath.h>

#include <cstdint>
#include <cstdio>
#include <ctime>
#include <map>
#include <string>
#include <string_view>

// An SFTP server's work without I/O: a request taken, its answer made, over a
// tree (tree.h: an io::fs) whose every path went through the resolver first,
// then through server_options::authorize. The version
// (INIT, VERSION 3 with OpenSSH's extensions), the handles of open files
// and directories (at most server_options::max_handles), each request's
// rules: a path followed or not on its last component as POSIX does it, a
// read-only server refusing every change, OpenSSH's SYMLINK order (the
// target first, the link second: what its sftp-server and sftp send, the
// reverse of draft-02's text), the modes a client gives masked and its
// chown refused unless the options allow them.
namespace sgcl::inline v1::net::sftp::detail {
    class ServerCore {
    public:
        // `user`: the session's, what authorize is told (never mapped)
        SGCL_API ServerCore(io::fs tree, const server_options& o, const string& user = {});

        ServerCore(const ServerCore&) = delete;

        SGCL_API ~ServerCore();

        // One packet (its type and payload, without the length) taken, its
        // answer appended to out with its length; false when the session
        // must end (no INIT first, a packet that cannot be read)
        SGCL_API bool handle(const uint8_t* p, size_t n, Bytes& out);

        SGCL_INLINE_HOT size_t open_handles() const noexcept {
            return _handles.size();
        }

        // The bytes the open directory handles' names hold (the tests)
        SGCL_INLINE_HOT size_t listing_bytes() const noexcept {
            return _listing;
        }

        // The tree served (the tests: next_handle, the files open)
        SGCL_INLINE_HOT Tree& tree() noexcept {
            return _tree;
        }

    private:
        struct Handle {
            bool dir = false;
            int fh = -1;
            // An open directory: its name in the tree and the names read_dir
            // gave at OPENDIR, each followed by a NUL; READDIR stats a batch
            // of them as it answers (module review D1: the whole listing
            // with its attributes was held, 256 handles a session).
            // plain: a session's names, released at CLOSE or the session's
            // end at once (the core lives on the serving thread's stack),
            // their bytes within the session's listing budget (_listing)
            std::string dir_rel;
            std::string names;
            size_t pos = 0;         // the next name's offset in names
            size_t charged = 0;     // the bytes counted against the budget
        };

        SGCL_API void _status(Bytes& out, uint32_t id, uint32_t code, std::string_view message = {});

        SGCL_API void _errno(Bytes& out, uint32_t id, int e);

        SGCL_API void _handle_reply(Bytes& out, uint32_t id, uint32_t h);

        SGCL_API void _attrs_reply(Bytes& out, uint32_t id, const Attrs& a);

        SGCL_API void _name_reply(Bytes& out, uint32_t id, std::string_view name);

        // The handle a request names, or null
        Handle* _get(const Span& s, uint32_t& key) {
            if (s.n != 4) {
                return nullptr;
            }
            key = load32(s.p);
            auto it = _handles.find(key);
            return it == _handles.end() ? nullptr : &it->second;
        }

        bool _room() const noexcept {
            return _handles.size() < _max_handles;
        }

        // A mode the client gives, as the options let it be: the
        // permission bits, a directory's sticky bit; all twelve with
        // keep_special_bits (io::detail::safe_mode)
        SGCL_INLINE_HOT uint32_t _mode(uint32_t m, bool directory) const noexcept {
            return io::detail::safe_mode(m, directory, _keep_special);
        }

        // The attributes a client sets, as the options let them be: its
        // owner and group refused (false) unless allow_chown or they are the
        // ones the file has (a no-op, as OpenSSH's sftp-server's chown of a
        // file to its owner), the mode masked. `rel` names what they are set
        // on (a directory keeps its sticky bit), null for the open file `fh`
        SGCL_API bool _settable(Attrs& a, const std::string* rel, int fh = -1);

        SGCL_API uint32_t _add(Handle h);

        // A client's path as the tree's name `rel` ("" the root): resolved
        // within the tree; with server_options::authorize, mapped and
        // authorized first (_mapped). 0, an errno value, or Denied with the
        // hook's reason in _denied
        SGCL_API int _path(const Span& s, bool follow, std::string& rel, io::fs_op op);

        // The hook's answer for a name of the client's (DESIGN 534: the
        // mapping first, the authorization of what it maps to): allow (the
        // name itself, the tree's root its root), replace (the hook's name;
        // its root the name taken off its end, "" when it does not end with
        // it), deny or a throw: Denied
        SGCL_API int _ask(io::fs_op op, const std::string& name, std::string& tree_name, std::string& root);

        // A path through the hook: cleaned as text against the home (".."
        // takes the element before it), the hook asked, the name walked
        // below the root it mapped to (links followed there, never out of
        // it: an absolute target from that root, ".." stopping at it); a
        // name a link changed asked again, its answer under the same root
        // or Denied. A renaming answer is the tree's name as it is (the
        // strict calls refuse a link on its way). `rel` the tree's name,
        // `view` the client's (what REALPATH answers)
        SGCL_API int _mapped(std::string_view path, bool follow, io::fs_op op, std::string& rel, std::string& view);

        // The answer to a path that _path refused: the hook's deny as
        // SSH_FX_PERMISSION_DENIED with its reason, an errno as its status
        SGCL_API void _refused(Bytes& out, uint32_t id, int e);

        static constexpr int Denied = -1;
        static constexpr int Threw = -2;   // the authorize hook threw: SSH_FX_FAILURE "internal error" (DESIGN 1244)

        // "~" and "~/…" of expand-path: the home's
        SGCL_API bool _expand(std::string_view p, std::string& out);

        SGCL_API static std::string _longname(const DirEntry& e);

        SGCL_API void _request(uint8_t type, uint32_t id, Reader& r, Bytes& out);

        SGCL_API void _rename(Bytes& out, uint32_t id, const Span& from, const Span& to, bool replace);

        SGCL_API void _extended(std::string_view name, uint32_t id, Reader& r, Bytes& out);

        Tree _tree;
        function<decision<string>(const access&)> _authorize_hook;
        function<void(const string&)> _on_error;
        string _user;
        std::string _denied;   // the reason of the last deny
        bool _read_only;
        bool _allow_chown;
        bool _keep_special;
        uint32_t _max_handles;
        size_t _max_listing;        // server_options::max_listing_bytes (at least 1)
        size_t _listing = 0;        // the bytes the open directory handles' names hold
        std::string _home;
        bool _started = false;
        std::map<uint32_t, Handle> _handles;
        uint32_t _next = 1;
    };
}
