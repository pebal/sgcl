//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/sftp/detail/server_core.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/decision.h>
#include <sgcl/core/string.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/net/sftp/detail/codes.h>
#include <sgcl/net/sftp/types.h>
#include <src/io/detail/dir_walk.h>
#include <src/net/sftp/detail/protocol.h>
#include <src/net/sftp/detail/server_core.h>
#include <src/io/detail/fs_server.h>
#include <src/net/sftp/detail/tree.h>
#include <src/net/detail/thrown.h>
#include <sgcl/core/detail/text_checks.h>   // escape_controls (RULES 4 "Errors")

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <exception>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::sftp::detail {
    ServerCore::ServerCore(io::fs tree, const server_options& o, const string& user)
    : _tree(std::move(tree))
    , _authorize_hook(o.authorize)
    , _on_error(o.on_error)
    , _user(user)
    , _read_only(o.read_only)
    , _allow_chown(o.allow_chown)
    , _keep_special(o.keep_special_bits)
    , _max_handles(o.max_handles ? o.max_handles : 1)
    , _max_listing(o.max_listing_bytes ? o.max_listing_bytes : 1)
    , _home(std::string(o.home.as_string_view())) {
        std::string rel;
        if (_authorize_hook) {
            // the client's view: the home as text, never looked up in the tree
            if (io::detail::fs_clean(_home, rel) != 0 || rel == ".") {
                rel.clear();
            }
        } else if (resolve(_tree, _home, "/", true, rel) != 0) {
            rel.clear();
        }
        _home = "/" + rel;
    }

    ServerCore::~ServerCore() {
        _tree.close_all();
    }

    bool ServerCore::handle(const uint8_t* p, size_t n, Bytes& out) {
        Reader r(p, n);
        const uint8_t type = r.u8();
        if (!r.ok()) {
            return false;
        }
        if (!_started) {
            if (type != FxpInit) {
                return false;
            }
            (void)r.u32();   // the client's version: 3 is answered whatever it says
            _started = true;
            Writer w(out);
            size_t at = begin_packet(w, FxpVersion);
            w.u32(Version);
            for (auto& [name, version] : extensions) {
                w.string(name).string(version);
            }
            end_packet(w, at);
            return true;
        }
        const uint32_t id = r.u32();
        if (!r.ok()) {
            return false;
        }
        _request(type, id, r, out);
        return true;
    }

    int ServerCore::_path(const Span& s, bool follow, std::string& rel, io::fs_op op) {
        if (!_authorize_hook) {
            return resolve(_tree, s.view(), _home, follow, rel);
        }
        std::string view;
        return _mapped(s.view(), follow, op, rel, view);
    }

    int ServerCore::_ask(io::fs_op op, const std::string& name, std::string& tree_name, std::string& root) {
        access a;
        a.user = _user;
        a.op = op;
        a.name = string(name);
        decision<string> d;
        try {
            d = _authorize_hook(a);
        } catch (...) {
            // the request failed with a fixed text, the exception told to
            // on_error alone (DESIGN 1244); the session goes on
            net::detail::tell_error(_on_error, "sftp", net::detail::thrown_text(string::concat("authorize, for ", sgcl::detail::escape_controls(_user.as_string_view())), std::current_exception()));
            return Threw;
        }
        switch (d.verdict) {
            case verdict::allow:
                tree_name = name;
                root = ".";
                return 0;
            case verdict::deny:
                _denied.assign(d.reason.data(), d.reason.size());
                return Denied;
            case verdict::replace:
                if (!io::detail::valid_fs_name(d.value.as_string_view())) {
                    _denied = "the authorize hook gave no valid name";
                    return Denied;
                }
                tree_name.assign(d.value.data(), d.value.size());
                if (!io::detail::fs_mapped_root(tree_name, name, root)) {
                    root.clear();
                }
                return 0;
        }
        _denied.clear();
        return Denied;
    }

    int ServerCore::_mapped(std::string_view path, bool follow, io::fs_op op, std::string& rel, std::string& view) {
        if (path.find('\0') != std::string_view::npos || path.size() > MaxResolved) {
            return EINVAL;
        }
        std::string full;
        if ((path.empty() || path[0] != '/') && _home != "/") {
            full.reserve(_home.size() + 1 + path.size());
            full.append(_home).append(1, '/');
        }
        full.append(path);
        std::string n;
        if (int e = io::detail::fs_clean(full, n); e) {
            return e;
        }
        view = n;
        std::string name, root;
        if (int e = _ask(op, n, name, root); e) {
            return e;
        }
        if (root.empty()) {   // a name renamed: the tree's as it is
            rel = name == "." ? std::string() : name;
            return 0;
        }
        auto r = io::detail::resolve_within(_tree.fs(), root, string(n), follow);
        if (!r) {
            return errno_of(r.error());
        }
        if (r->as_string_view() != n) {
            // a link on the way changed the name: what it leads to asked
            // again, within the same root, never out of it
            view.assign(r->data(), r->size());
            std::string again;
            if (int e = _ask(op, view, name, again); e) {
                return e;
            }
            if (again != root) {
                _denied = "a link leads out of the area the name is mapped to";
                return Denied;
            }
        }
        rel = name == "." ? std::string() : name;
        return 0;
    }

    void ServerCore::_refused(Bytes& out, uint32_t id, int e) {
        if (e == Denied) {
            return _status(out, id, FxPermissionDenied, _denied.empty() ? std::string_view(status_text(FxPermissionDenied)) : std::string_view(_denied));
        }
        if (e == Threw) {
            return _status(out, id, FxFailure, "internal error");
        }
        _errno(out, id, e);
    }

    void ServerCore::_status(Bytes& out, uint32_t id, uint32_t code, std::string_view message) {
        Writer w(out);
        size_t at = begin_packet(w, FxpStatus);
        w.u32(id).u32(code).string(message.empty() ? std::string_view(status_text(code)) : message).string("");
        end_packet(w, at);
    }

    void ServerCore::_errno(Bytes& out, uint32_t id, int e) {
        const uint32_t code = status_of_errno(e);
        if (code == FxFailure) {
            _status(out, id, code, std::strerror(e));
        } else {
            _status(out, id, code);
        }
    }

    void ServerCore::_handle_reply(Bytes& out, uint32_t id, uint32_t h) {
        Writer w(out);
        size_t at = begin_packet(w, FxpHandle);
        uint8_t b[4];
        store32(b, h);
        w.u32(id).string(b, 4);
        end_packet(w, at);
    }

    void ServerCore::_attrs_reply(Bytes& out, uint32_t id, const Attrs& a) {
        Writer w(out);
        size_t at = begin_packet(w, FxpAttrs);
        w.u32(id);
        write_attrs(w, a);
        end_packet(w, at);
    }

    void ServerCore::_name_reply(Bytes& out, uint32_t id, std::string_view name) {
        Writer w(out);
        size_t at = begin_packet(w, FxpName);
        w.u32(id).u32(1).string(name).string(name);
        write_attrs(w, Attrs{});
        end_packet(w, at);
    }

    bool ServerCore::_settable(Attrs& a, const std::string* rel, int fh) {
        const bool chown = (a.flags & AttrUidGid) && !_allow_chown;
        const bool mode = (a.flags & AttrPermissions) && !_keep_special;
        Attrs st;
        bool have = false;
        if (chown || (mode && rel)) {
            have = (rel ? _tree.lstat(*rel, st) : _tree.fstat(fh, st)) == 0;
        }
        if (chown) {
            if (!have || !(st.flags & AttrUidGid) || st.uid != a.uid || st.gid != a.gid) {
                return false;
            }
            a.flags &= ~uint32_t(AttrUidGid);   // the owner it has: nothing to change
        }
        if (a.flags & AttrPermissions) {
            const bool directory = rel && have && (st.permissions & S_IFMT) == S_IFDIR;
            a.permissions = _mode(a.permissions, directory);
        }
        return true;
    }

    uint32_t ServerCore::_add(Handle h) {
        while (_handles.count(_next) || _next == 0) {
            ++_next;
        }
        uint32_t key = _next++;
        _handles.emplace(key, std::move(h));
        return key;
    }

    bool ServerCore::_expand(std::string_view p, std::string& out) {
        if (p.empty() || p[0] != '~') {
            out.assign(p);
            return true;
        }
        if (p.size() > 1 && p[1] != '/') {
            return false;   // another user's home: there is none here
        }
        out = _home + std::string(p.substr(1));
        return true;
    }

    auto ServerCore::_longname(const DirEntry& e) -> std::string {
        const uint32_t m = e.attrs.permissions;
        char kind = '-';
        switch (m & S_IFMT) {
            case S_IFDIR: kind = 'd'; break;
            case S_IFLNK: kind = 'l'; break;
            case S_IFCHR: kind = 'c'; break;
            case S_IFBLK: kind = 'b'; break;
            case S_IFIFO: kind = 'p'; break;
            case S_IFSOCK: kind = 's'; break;
            default: break;
        }
        const char rwx[] = "rwxrwxrwx";
        char perm[11];
        perm[0] = kind;
        for (int i = 0; i < 9; ++i) {
            perm[1 + i] = (m & (0400 >> i)) ? rwx[i] : '-';
        }
        perm[10] = 0;
        // an entry without its times (one version 3 cannot carry, or no
        // attributes) shows "?" for the date, as ls does for what it cannot
        // read, never a date the file does not have
        char when[32] = "           ?";
        if (e.attrs.flags & AttrAcModTime) {
            time_t t = time_t(e.attrs.mtime);
            struct tm tmv;
            if (::gmtime_r(&t, &tmv)) {
                std::strftime(when, sizeof when, "%b %e %H:%M", &tmv);
            }
        }
        char line[512];
        std::snprintf(line, sizeof line, "%s    1 %-8u %-8u %8llu %s ", perm, e.attrs.uid, e.attrs.gid, (unsigned long long)e.attrs.size, when);
        return std::string(line) + e.name;
    }

    void ServerCore::_request(uint8_t type, uint32_t id, Reader& r, Bytes& out) {
        switch (type) {
            case FxpOpen: {
                Span path = r.string();
                uint32_t pflags = r.u32();
                Attrs a;
                if (!read_attrs(r, a)) {
                    return _status(out, id, FxBadMessage);
                }
                const bool change = pflags & (FxfWrite | FxfAppend | FxfCreat | FxfTrunc);
                if (_read_only && change) {
                    return _status(out, id, FxPermissionDenied);
                }
                if (!(pflags & (FxfRead | FxfWrite))) {
                    pflags |= FxfRead;
                }
                if (!_room()) {
                    return _status(out, id, FxFailure, "too many open handles");
                }
                std::string rel;
                const io::fs_op op = (pflags & FxfCreat) ? io::fs_op::create : change ? io::fs_op::write : io::fs_op::read;
                if (int e = _path(path, true, rel, op); e) {
                    return _refused(out, id, e);
                }
                int fh;
                if (int e = _tree.open(rel, pflags, (a.flags & AttrPermissions) ? _mode(a.permissions, false) : 0666, fh); e) {
                    return _errno(out, id, e);
                }
                Handle h;
                h.fh = fh;
                return _handle_reply(out, id, _add(std::move(h)));
            }
            case FxpClose: {
                Span hs = r.string();
                uint32_t key;
                Handle* h = _get(hs, key);
                if (!r.ok() || !h) {
                    return _status(out, id, FxFailure, "no such handle");
                }
                if (!h->dir) {
                    _tree.close(h->fh);
                }
                _listing -= h->charged;   // the names' bytes back to the session's budget
                _handles.erase(key);
                return _status(out, id, FxOk);
            }
            case FxpRead: {
                Span hs = r.string();
                uint64_t offset = r.u64();
                uint32_t len = r.u32();
                uint32_t key;
                Handle* h = _get(hs, key);
                if (!r.ok()) {
                    return _status(out, id, FxBadMessage);
                }
                if (!h || h->dir) {
                    return _status(out, id, FxFailure, "no such file handle");
                }
                len = std::min(len, MaxData);
                Writer w(out);
                size_t at = begin_packet(w, FxpData);
                w.u32(id);
                size_t len_at = w.begin_string();
                size_t data_at = out.size();
                out.resize(data_at + len);
                size_t got = 0;
                int e = _tree.read(h->fh, offset, out.data() + data_at, len, got);
                if (e || got == 0) {
                    out.resize(at);
                    return e ? _errno(out, id, e) : _status(out, id, FxEof);
                }
                out.resize(data_at + got);
                w.end_string(len_at);
                end_packet(w, at);
                return;
            }
            case FxpWrite: {
                Span hs = r.string();
                uint64_t offset = r.u64();
                Span data = r.string();
                uint32_t key;
                Handle* h = _get(hs, key);
                if (!r.ok()) {
                    return _status(out, id, FxBadMessage);
                }
                if (!h || h->dir) {
                    return _status(out, id, FxFailure, "no such file handle");
                }
                if (_read_only) {
                    return _status(out, id, FxPermissionDenied);
                }
                if (int e = _tree.write(h->fh, offset, data.p, data.n); e) {
                    return _errno(out, id, e);
                }
                return _status(out, id, FxOk);
            }
            case FxpLstat:
            case FxpStat: {
                Span path = r.string();
                if (!r.ok()) {
                    return _status(out, id, FxBadMessage);
                }
                std::string rel;
                if (int e = _path(path, type == FxpStat, rel, io::fs_op::stat); e) {
                    return _refused(out, id, e);
                }
                Attrs a;
                if (int e = _tree.lstat(rel, a); e) {
                    return _errno(out, id, e);
                }
                return _attrs_reply(out, id, a);
            }
            case FxpFstat: {
                Span hs = r.string();
                uint32_t key;
                Handle* h = _get(hs, key);
                if (!r.ok() || !h || h->dir) {
                    return _status(out, id, FxFailure, "no such file handle");
                }
                Attrs a;
                if (int e = _tree.fstat(h->fh, a); e) {
                    return _errno(out, id, e);
                }
                return _attrs_reply(out, id, a);
            }
            case FxpSetstat:
            case FxpFsetstat: {
                Span target = r.string();
                Attrs a;
                if (!read_attrs(r, a)) {
                    return _status(out, id, FxBadMessage);
                }
                if (_read_only) {
                    return _status(out, id, FxPermissionDenied);
                }
                if (type == FxpFsetstat) {
                    uint32_t key;
                    Handle* h = _get(target, key);
                    if (!h || h->dir) {
                        return _status(out, id, FxFailure, "no such file handle");
                    }
                    if (!_settable(a, nullptr, h->fh)) {
                        return _status(out, id, FxPermissionDenied);
                    }
                    if (int e = _tree.fsetstat(h->fh, a); e) {
                        return _errno(out, id, e);
                    }
                    return _status(out, id, FxOk);
                }
                std::string rel;
                if (int e = _path(target, true, rel, io::fs_op::set_info); e) {
                    return _refused(out, id, e);
                }
                if (!_settable(a, &rel)) {
                    return _status(out, id, FxPermissionDenied);
                }
                if (int e = _tree.setstat(rel, a, true); e) {
                    return _errno(out, id, e);
                }
                return _status(out, id, FxOk);
            }
            case FxpOpendir: {
                Span path = r.string();
                if (!r.ok()) {
                    return _status(out, id, FxBadMessage);
                }
                if (!_room()) {
                    return _status(out, id, FxFailure, "too many open handles");
                }
                std::string rel;
                if (int e = _path(path, true, rel, io::fs_op::read_dir); e) {
                    return _refused(out, id, e);
                }
                Handle h;
                h.dir = true;
                size_t count = 0;
                if (int e = _tree.names(rel, h.names, count); e) {
                    return _errno(out, id, e);
                }
                // the names as allocated (the string's room and its NUL; an
                // empty directory's none) against what the session's open
                // listings leave of the budget: refused whole, never cut
                // (RULES §5)
                const size_t cost = h.names.empty() ? 0 : h.names.capacity() + 1;
                if (cost > _max_listing - _listing) {
                    char why[128];
                    std::snprintf(why, sizeof why, "the session's listing budget (%zu bytes) is spent: %zu held, %zu more asked", _max_listing, _listing,
                                  cost);
                    return _status(out, id, FxFailure, why);
                }
                h.charged = cost;
                _listing += cost;
                h.dir_rel = std::move(rel);
                return _handle_reply(out, id, _add(std::move(h)));
            }
            case FxpReaddir: {
                Span hs = r.string();
                uint32_t key;
                Handle* h = _get(hs, key);
                if (!r.ok() || !h || !h->dir) {
                    return _status(out, id, FxFailure, "no such directory handle");
                }
                // a batch of up to 100 names, each lstat'ed now: an entry
                // gone since OPENDIR (ENOENT) is left out, as a directory read
                // now would not show it; one whose lstat fails otherwise is
                // listed with no attributes (flags 0), its name kept, never
                // dropped without a word (RULES §5)
                Writer w(out);
                size_t at = 0;
                uint32_t count = 0;
                size_t count_at = 0;
                DirEntry e;
                while (count < 100 && h->pos < h->names.size()) {
                    const size_t nul = h->names.find('\0', h->pos);
                    e.name.assign(h->names, h->pos, nul - h->pos);
                    h->pos = nul + 1;
                    const std::string entry = h->dir_rel.empty() ? e.name : h->dir_rel + "/" + e.name;
                    e.attrs = Attrs();
                    if (int le = _tree.lstat(entry, e.attrs); le == ENOENT) {
                        continue;
                    } else if (le != 0) {
                        e.attrs = Attrs();
                    }
                    if (count == 0) {
                        at = begin_packet(w, FxpName);
                        w.u32(id);
                        count_at = out.size();
                        w.u32(0);
                    }
                    w.string(e.name).string(_longname(e));
                    write_attrs(w, e.attrs);
                    ++count;
                }
                if (count == 0) {
                    return _status(out, id, FxEof);
                }
                store32(out.data() + count_at, count);
                end_packet(w, at);
                return;
            }
            case FxpRemove:
            case FxpRmdir: {
                Span path = r.string();
                if (!r.ok()) {
                    return _status(out, id, FxBadMessage);
                }
                if (_read_only) {
                    return _status(out, id, FxPermissionDenied);
                }
                std::string rel;
                if (int e = _path(path, false, rel, io::fs_op::remove); e) {
                    return _refused(out, id, e);
                }
                int e = type == FxpRemove ? _tree.remove(rel) : _tree.rmdir(rel);
                return e ? _errno(out, id, e) : _status(out, id, FxOk);
            }
            case FxpMkdir: {
                Span path = r.string();
                Attrs a;
                if (!read_attrs(r, a)) {
                    return _status(out, id, FxBadMessage);
                }
                if (_read_only) {
                    return _status(out, id, FxPermissionDenied);
                }
                std::string rel;
                if (int e = _path(path, false, rel, io::fs_op::mkdir); e) {
                    return _refused(out, id, e);
                }
                int e = _tree.mkdir(rel, (a.flags & AttrPermissions) ? _mode(a.permissions, true) : 0777);
                return e ? _errno(out, id, e) : _status(out, id, FxOk);
            }
            case FxpRealpath: {
                Span path = r.string();
                if (!r.ok()) {
                    return _status(out, id, FxBadMessage);
                }
                std::string rel;
                if (_authorize_hook) {
                    // the client's view (a deny: the path's text, nothing looked up)
                    std::string view;
                    if (int e = _mapped(path.view(), true, io::fs_op::stat, rel, view); e && e != Denied) {
                        return _refused(out, id, e);   // an errno, or the hook's throw
                    }
                    return _name_reply(out, id, view == "." ? std::string("/") : "/" + view);
                }
                if (int e = resolve(_tree, path.view(), _home, true, rel); e) {
                    return _errno(out, id, e);
                }
                return _name_reply(out, id, "/" + rel);
            }
            case FxpRename: {
                Span from = r.string();
                Span to = r.string();
                if (!r.ok()) {
                    return _status(out, id, FxBadMessage);
                }
                return _rename(out, id, from, to, false);
            }
            case FxpReadlink: {
                Span path = r.string();
                if (!r.ok()) {
                    return _status(out, id, FxBadMessage);
                }
                std::string rel, target;
                if (int e = _path(path, false, rel, io::fs_op::read_link); e) {
                    return _refused(out, id, e);
                }
                if (int e = _tree.readlink(rel, target); e) {
                    return _errno(out, id, e);
                }
                return _name_reply(out, id, target);
            }
            case FxpSymlink: {
                // OpenSSH's order: the target first, the link second
                Span target = r.string();
                Span link = r.string();
                if (!r.ok()) {
                    return _status(out, id, FxBadMessage);
                }
                if (_read_only) {
                    return _status(out, id, FxPermissionDenied);
                }
                if (target.n > 4096) {
                    return _status(out, id, FxFailure, "a target longer than 4096 bytes");
                }
                if (target.view().find('\0') != std::string_view::npos) {
                    return _status(out, id, FxFailure, "a target with a NUL");
                }
                std::string rel;
                if (int e = _path(link, false, rel, io::fs_op::symlink); e) {
                    return _refused(out, id, e);
                }
                int e = _tree.symlink(std::string(target.view()), rel);
                return e ? _errno(out, id, e) : _status(out, id, FxOk);
            }
            case FxpExtended: {
                Span name = r.string();
                if (!r.ok()) {
                    return _status(out, id, FxBadMessage);
                }
                return _extended(name.view(), id, r, out);
            }
            default:
                return _status(out, id, FxOpUnsupported);
        }
    }

    void ServerCore::_rename(Bytes& out, uint32_t id, const Span& from, const Span& to, bool replace) {
        if (_read_only) {
            return _status(out, id, FxPermissionDenied);
        }
        std::string a, b;
        if (int e = _path(from, false, a, io::fs_op::rename_from); e) {
            return _refused(out, id, e);
        }
        if (int e = _path(to, false, b, io::fs_op::rename_to); e) {
            return _refused(out, id, e);
        }
        int e = _tree.rename(a, b, replace);
        return e ? _errno(out, id, e) : _status(out, id, FxOk);
    }

    void ServerCore::_extended(std::string_view name, uint32_t id, Reader& r, Bytes& out) {
        if (name == "posix-rename@openssh.com") {
            Span from = r.string();
            Span to = r.string();
            if (!r.ok()) {
                return _status(out, id, FxBadMessage);
            }
            return _rename(out, id, from, to, true);
        }
        if (name == "hardlink@openssh.com") {
            Span from = r.string();
            Span to = r.string();
            if (!r.ok()) {
                return _status(out, id, FxBadMessage);
            }
            if (_read_only) {
                return _status(out, id, FxPermissionDenied);
            }
            std::string a, b;
            if (int e = _path(from, true, a, io::fs_op::link); e) {   // the file a symlink names, within the root
                return _refused(out, id, e);
            }
            if (int e = _path(to, false, b, io::fs_op::link); e) {
                return _refused(out, id, e);
            }
            int e = _tree.link(a, b);
            return e ? _errno(out, id, e) : _status(out, id, FxOk);
        }
        if (name == "statvfs@openssh.com" || name == "fstatvfs@openssh.com") {
            std::string rel;
            if (name == "statvfs@openssh.com") {
                Span path = r.string();
                if (!r.ok()) {
                    return _status(out, id, FxBadMessage);
                }
                if (int e = _path(path, true, rel, io::fs_op::stat); e) {
                    return _refused(out, id, e);
                }
            } else {
                Span hs = r.string();
                uint32_t key;
                if (!r.ok() || !_get(hs, key)) {
                    return _status(out, id, FxFailure, "no such handle");
                }
                rel = "";   // the file system of the served tree
            }
            file_system_info v;
            if (int e = _tree.statvfs(rel, v); e) {
                return _errno(out, id, e);
            }
            Writer w(out);
            size_t at = begin_packet(w, FxpExtendedReply);
            w.u32(id).u64(v.block_size).u64(v.fragment_size).u64(v.blocks).u64(v.blocks_free).u64(v.blocks_available).u64(v.files).u64(v.files_free).u64(v.files_available)
                .u64(v.id).u64(v.flags).u64(v.max_name_length);
            end_packet(w, at);
            return;
        }
        if (name == "fsync@openssh.com") {
            Span hs = r.string();
            uint32_t key;
            Handle* h = _get(hs, key);
            if (!r.ok() || !h || h->dir) {
                return _status(out, id, FxFailure, "no such file handle");
            }
            int e = _tree.fsync(h->fh);
            return e ? _errno(out, id, e) : _status(out, id, FxOk);
        }
        if (name == "lsetstat@openssh.com") {
            Span path = r.string();
            Attrs a;
            if (!read_attrs(r, a)) {
                return _status(out, id, FxBadMessage);
            }
            if (_read_only) {
                return _status(out, id, FxPermissionDenied);
            }
            std::string rel;
            if (int e = _path(path, false, rel, io::fs_op::set_info); e) {
                return _refused(out, id, e);
            }
            if (!_settable(a, &rel)) {
                return _status(out, id, FxPermissionDenied);
            }
            int e = _tree.setstat(rel, a, false);
            return e ? _errno(out, id, e) : _status(out, id, FxOk);
        }
        if (name == "limits@openssh.com") {
            Writer w(out);
            size_t at = begin_packet(w, FxpExtendedReply);
            w.u32(id).u64(MaxPacket).u64(MaxData).u64(MaxData).u64(_max_handles);
            end_packet(w, at);
            return;
        }
        if (name == "expand-path@openssh.com") {
            Span path = r.string();
            if (!r.ok()) {
                return _status(out, id, FxBadMessage);
            }
            std::string p, rel;
            if (!_expand(path.view(), p)) {
                return _status(out, id, FxFailure, "no such user");
            }
            if (_authorize_hook) {
                std::string view;
                if (int e = _mapped(p, true, io::fs_op::stat, rel, view); e && e != Denied) {
                    return _refused(out, id, e);   // an errno, or the hook's throw
                }
                return _name_reply(out, id, view == "." ? std::string("/") : "/" + view);
            }
            if (int e = resolve(_tree, p, _home, true, rel); e) {
                return _errno(out, id, e);
            }
            return _name_reply(out, id, "/" + rel);
        }
        if (name == "home-directory") {
            (void)r.string();   // the user: one home here, the session's
            return _name_reply(out, id, _home);
        }
        return _status(out, id, FxOpUnsupported);
    }
}
