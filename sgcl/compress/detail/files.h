//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/detail/beneath.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/compress/detail/counted_engine.h>
#include <sgcl/compress/error.h>
#include <sgcl/io/error.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/file.h>
#include <sgcl/io/functions.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// What the archives' one-line forms share (tar, zip and sevenzip's
// extract and create, DESIGN 285/312): the tree of a directory as the
// entries of an archive, and the writing of entries under a directory with
// the links made last. Plain memory: std strings of paths and names, no
// tracked word, on the stack of the call.
namespace sgcl::inline v1::compress::detail {
    // One thing under a directory, as an archive holds it: its name from
    // the directory, '/' between the parts, without a trailing '/'
    struct TreeEntry {
        std::string name;
        std::string path;     // on disk
        io::file_type type = io::file_type::unknown;
        io::permissions mode = io::permissions::none;
        io::file_time modified;
        uint64_t size = 0;
        std::string target;   // a symlink's
    };

    // An io error of a create's step as the archive's: a code of this
    // module carried by a writer (an entry it refuses) back as itself, a
    // failure of a file as errc::io; neither has a place in any data
    SGCL_API error archive_error(const io::error& e) noexcept;

    SGCL_INLINE_HOT time::datetime datetime_of(io::file_time t) noexcept {
        return time::datetime::from_unix_nano(int64_t(t.time_since_epoch().count()), time::zone::utc());
    }

    // The file a writer's add_file adds, open, with what its entry takes
    // from it: the mode, the time, the size, read from the file opened
    struct SourceFile {
        io::file file;
        io::file_info info;
    };

    // The file at path opened for an entry named `name` of `format`
    // ("zip", "tar", "7z"), links followed; nothing of the archive is
    // touched yet, so none of these errors is the archive's: a name that
    // ends in '/' (a directory's), a path that is not a regular file
    // (checked before the open, which on a FIFO would wait for a writer,
    // and again on the file opened), and the errors of stat and open
    SGCL_API expected<SourceFile, error> open_source(string_view path, string_view name, const char* format) noexcept;

    // The same for a writer's async_add_file: the stat and the open on
    // the blocking pool (a regular file's, which RULES 3.15a lets a pool
    // thread make), the task holding the path and the name
    SGCL_API async::task<expected<SourceFile, error>> async_open_source(string path, string name, const char* format) noexcept;

    // The tree under dir in lexical order, a directory before what it
    // holds: directories, regular files and symbolic links (their targets
    // read); what is none of them (a socket, a device, a fifo) left out,
    // as tar -c of GNU warns and zip leaves them. Links are not followed
    SGCL_API expected<std::vector<TreeEntry>, error> list_tree(string_view dir) noexcept;

    // The links of one archive, checked against each other: a link's
    // target is checked as text from the link's directory
    // (link_stays_inside), every part taken for a directory; a part that is
    // another symbolic link of the same archive takes the kernel where that
    // link points, and from there ".." climbs where the text does not ("a"
    // -> ".", "t" -> "a/..": t is the directory's parent). So no path that
    // goes through one of the archive's symbolic links is taken: an entry's
    // name, a symbolic link's target from its directory, a hard link's
    // target (which must not be a symbolic link itself either: a hard link
    // to one is a second link whose text is read from another directory).
    // In whatever order the archive lists them: the targets are checked
    // once every link is listed, before any is made; a name is checked
    // against the links listed before it (through_link) and, where the
    // names are read once in order (tar), every link against the names
    // listed before it (name, named_through). The names are compared as
    // bytes; what a file system takes for one name in other bytes (case on
    // APFS and HFS+, a Unicode normalization) is the disk's: each link's
    // target is resolved on disk before it is made (TreeWriter::finish,
    // link_resolves_beneath_at), and a ".." after a part not there yet is
    // refused there.
    //
    // The names are kept as a tree of their parts, a node per part under
    // the node of the parts before it (the key: the parent's number and the
    // part's bytes, under KeyedHash), so that a path is looked up part by
    // part, each part's bytes hashed once: linear in the path, where
    // looking up each of its prefixes whole would be quadratic in it (a
    // name of 64 KB of "a/" is 32 768 prefixes). A node is kept for each
    // part of a symbolic link's name, and for each part of a name with
    // something after it (a directory the name goes through): no more
    // nodes than the directories the extraction makes.
    class ArchiveLinks {
    public:
        struct Link {
            std::string name;     // cleaned: the parts joined by '/'
            std::string target;   // as the archive has it
            bool hard;
        };

        SGCL_API void symlink(std::string_view name, std::string_view target) noexcept;

        SGCL_API void hardlink(std::string_view name, std::string_view target) noexcept;

        // A name of the archive listed (any entry's, a link's among them):
        // the directories it goes through kept for named_through; with
        // `whole` the path itself too (a hard link's target, resolved whole)
        SGCL_API void name(std::string_view name, bool whole = false) noexcept;

        // Whether a name listed before (name) goes through `link`, a
        // symbolic link's name: the name would go through the link once it
        // is made, though it was checked before the link was listed
        SGCL_API bool named_through(std::string_view link) const noexcept;

        // Whether a name goes through one of the symbolic links listed so
        // far (a link that is the name itself is not gone through)
        SGCL_API bool through_link(std::string_view name) const noexcept;

        // Whether resolving the whole path meets a symbolic link listed so
        // far: a part through one, or the path naming one (a hard link's
        // target)
        bool reaches_link(std::string_view path) const noexcept {
            return passes(path, true);
        }

        // The first link whose target goes through a symbolic link of the
        // archive, or a hard link to one; null when none does
        SGCL_API const std::string* escaping() const noexcept;

        const std::vector<Link>& all() const noexcept {
            return _links;
        }

        // The plain memory the tree, the links and the scratch hold besides
        // the object, by their rooms (a writer's names: its holder counts it,
        // counted_engine.h; an extraction's are its call's)
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return _held + _children.bucket_count() * sizeof(void*) + _flags.capacity() + _links.capacity() * sizeof(Link) + heap_bytes(_key) +
                   _scratch_nodes.capacity() * sizeof(size_t) + _scratch_parts.capacity() * sizeof(std::string_view);
        }

        // A string's block, when it has one past its own object
        SGCL_INLINE_HOT static size_t heap_bytes(const std::string& s) noexcept {
            return s.capacity() > std::string().capacity() ? s.capacity() + 1 : 0;
        }

    private:
        static constexpr size_t Root = 0;
        static constexpr size_t None = size_t(-1);
        static constexpr uint8_t Symlink = 1;       // the node is a symbolic link's name
        static constexpr uint8_t GoneThrough = 2;   // a name listed goes through the node

        SGCL_API static std::string clean(std::string_view name) noexcept;

        // The key of a part under a node: the node's number, then the part
        SGCL_API void _key_of(size_t parent, std::string_view part) const noexcept;

        SGCL_API size_t _child(size_t parent, std::string_view part) const noexcept;

        SGCL_API size_t _make_child(size_t parent, std::string_view part) noexcept;

        // Whether resolving the path goes through a symbolic link of the
        // archive: a part that names one with anything after it (even a
        // "/" or a "."), or with `whole` the path itself naming one; a ".."
        // above the start is a yes too (the text check refuses it anyway).
        // A part under no node of the tree names no link, nor does any
        // part under it
        SGCL_API bool passes(std::string_view path, bool whole) const noexcept;

        // Plain (DESIGN 885): the tree is the data of one extraction (a
        // call's) or of an archive writer's names (WrittenNames, let go of at
        // the writer's close or first error), a node per directory the names
        // go through and per link; a writer let go of before its close keeps
        // it until the sweep: 50 B an entry of 4000 in 50 directories (a
        // waited collection after them, tar). The managed form (sgcl::map
        // under KeyedHash, the extraction's tree on its stack) is not settled
        // in DESIGN 885
        std::unordered_map<std::string, size_t, sgcl::detail::KeyedHash, std::equal_to<>> _children;   // plain: a node a directory the names go through (DESIGN 885)
        std::vector<uint8_t> _flags = std::vector<uint8_t>(1, uint8_t(0));   // plain: a byte a node (DESIGN 885); a node's, by its number; the root's first
        std::vector<Link> _links;   // plain: the links listed, their names and targets (DESIGN 885)
        bool _any_symlink = false;
        // the tree's nodes (each its key and number, a link and a hash beside
        // them) and the links' names and targets, added as they are made
        size_t _held = 0;
        // scratch of the lookups, kept so that a lookup allocates nothing
        // once they are large enough (one extraction's, one thread's)
        mutable std::string _key;                              // plain: scratch, one name's bytes
        mutable std::vector<size_t> _scratch_nodes;            // plain: scratch, one name's parts
        // plain: scratch, one name's parts
        mutable std::vector<std::string_view> _scratch_parts;
    };

    // What an archive's writer checks of each entry against the others it
    // writes, as extract checks an archive (DESIGN 543, audit compress-enc
    // 10): no name, symbolic link's target (from the link's directory) or
    // hard link's target goes through a symbolic link of the archive,
    // whether the link was written before it or after it. ArchiveLinks'
    // tree of parts holds it all: the links written, and the directories
    // the names and the targets written go through; each part is hashed
    // and kept once, so a name costs what its bytes do. The names come to
    // it already local (is_local_path). A refusal leaves the tree as it
    // is: the writer keeps that error and writes nothing more.
    //
    // A writer's state in managed memory holds it: the tree grows with the
    // entries written and is let go of at the close or the first error; a
    // writer let go of before then keeps it until the sweep, counted (DESIGN
    // 1417), so that writers let go of bring their cycle. Only a writer's
    // state holds one (an extraction's tree is an ArchiveLinks of its call)
    // counted: held_bytes() noted through CountedBytes after each take, given back by clear() and the destructor
    class WrittenNames {
    public:
        enum class Kind : uint8_t {
            other,
            symlink,
            hardlink
        };

        // nullptr: the entry may be written, and is counted; else why not.
        // target: a link's, as the archive has it (a symbolic link's name
        // with no target when the target is the entry's data)
        SGCL_INLINE_HOT const char* take(std::string_view name, Kind kind, std::string_view target) noexcept {
            const char* why = _take(name, kind, target);
            _counted.set(held_bytes());
            return why;
        }

        // The names let go of and their bytes given back
        SGCL_INLINE_HOT void clear() noexcept {
            _links = ArchiveLinks();
            _joined = std::string();
            _counted.set(0);
        }

        // The plain memory held besides the object, by the rooms
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return _links.held_bytes() + ArchiveLinks::heap_bytes(_joined);
        }

        // The bytes noted last (the tests)
        SGCL_INLINE_HOT size_t noted() const noexcept {
            return _counted.noted();
        }

    private:
        SGCL_API const char* _take(std::string_view name, Kind kind, std::string_view target) noexcept;

        ArchiveLinks _links;
        std::string _joined;   // plain: scratch, a symbolic link's target from its directory
        CountedBytes _counted;
    };

    // The writing of entries under a directory: the directory made and
    // opened, every entry made from its descriptor with no link followed
    // below it (io/detail/beneath.h: a link met on the way is
    // errc::insecure_path), a file there already replaced (its name
    // unlinked first: nothing is written through a hard link or a link
    // there), modes without the set-id bits (safe_mode), the links kept for
    // the end (no file is written through a link the archive made; a hard
    // link's target is written by then), their chains checked
    // (ArchiveLinks) and each symbolic link's target resolved against the
    // links on disk before it is made. A name longer than the system's
    // PATH_MAX is ENAMETOOLONG, checked once an entry, as the kernel
    // refused a path that long when it was opened whole: the walk of an
    // entry stays bounded. The directory of the last entry is kept open
    // (an archive lists the entries of one directory one after another,
    // and a directory before what it holds), so that the next entry in it
    // walks nothing; nothing of the extraction removes or replaces a
    // directory, so the descriptor kept is the directory its name is
    class TreeWriter {
    public:
        SGCL_API expected<void, error> start(string_view directory) noexcept;

        SGCL_INLINE_HOT const ArchiveLinks& links() const noexcept {
            return _links;
        }

        SGCL_API expected<void, error> directory(std::string_view name, io::permissions mode) noexcept;

        // A file made at the name, open for writing: its directories made
        // as they are missing, a file there unlinked first
        SGCL_API expected<io::file, error> create(std::string_view name, io::permissions mode) noexcept;

        // The modification time of a file made, through its descriptor
        SGCL_API static void set_modified(const io::file& f, const time::datetime& t) noexcept;

        // A file's data from the reader (an entry's: a handle, or a
        // reader held by its tracked_ptr) into a file made at the name; potentially throwing,
        // as the copy's read and the file's write are. A failure of the
        // reading is the reader's kept error when it keeps one (where it
        // was found), else a code of this module the reader gave, at the
        // entry's offset; a failure of the file has no place
        template<class R>
        expected<void, error> file(std::string_view name, io::permissions mode, optional<time::datetime> modified, const R& from, uint64_t offset) {
            auto f = create(name, mode);
            if (!f) {
                return unexpected(f.error());
            }
            auto copied = io::copy(*f, from);
            if (!copied) {
                (void)f->close();
                if constexpr (requires { from.last_error(); }) {
                    if (from.last_error()) {
                        return unexpected(*from.last_error());
                    }
                } else if constexpr (requires { from->last_error(); }) {
                    if (from->last_error()) {
                        return unexpected(*from->last_error());
                    }
                }
                const io::error& e = copied.error();
                if (&e.code().category() == &compress_category()) {
                    return unexpected(error(errc(e.code().value()), offset, string(e.message())));
                }
                return unexpected(no_place(e));
            }
            if (modified) {
                set_modified(*f, *modified);
            }
            if (auto closed = f->close(); !closed) {
                return unexpected(no_place(closed.error()));
            }
            return {};
        }

        SGCL_API void symlink(std::string_view name, std::string_view target) noexcept;

        // A hard link: the name of the archive's entry it is the same file as
        void hardlink(std::string_view name, std::string_view same_as) noexcept {
            _links.hardlink(name, same_as);
        }

        // The links, last: none made when a target goes through another
        // link of the archive; each symbolic link's target resolved against
        // what is on disk before it is made
        SGCL_API expected<void, error> finish() noexcept;

        // The links of the archive checked already (zip reads them before
        // anything is written): taken over, not listed again
        void take_links(ArchiveLinks&& links) noexcept {
            _links = std::move(links);
        }

    private:
        // The longest name an entry may have: the system's PATH_MAX, the
        // terminating NUL counted (a name of PATH_MAX bytes does not fit)
#if defined(PATH_MAX)
        static constexpr size_t NameMax = PATH_MAX;
#else
        static constexpr size_t NameMax = 4096;
#endif

        // Whether the name is too long for an entry: errno ENAMETOOLONG
        SGCL_API static bool _too_long(std::string_view name) noexcept;

        // The directory of parts [0, count) under the root, made as it is
        // missing: the one kept when it is that one, else walked from the
        // one kept when that is a directory on its way (its first parts),
        // else from the root, and kept. Borrowed: valid until the next call
        // of _parent or _keep. -1 and errno when it fails
        SGCL_API int _parent(const std::vector<std::string_view>& parts, size_t count) noexcept;

        // fd, a directory of `depth` parts named _key, kept; -1 kept as nothing
        SGCL_API int _hold(int fd, size_t depth) noexcept;

        // A directory made (parts [0, count)), kept as the next entry's
        SGCL_API void _keep(const std::vector<std::string_view>& parts, size_t count, sgcl::io::detail::UniqueFd&& fd) noexcept;

        // The sticky bit on a directory just made: mkdir takes only the
        // permission bits on macOS (XNU masks the mode with ACCESSPERMS;
        // POSIX leaves the other bits to the system), Linux keeps S_ISVTX.
        // The permission bits as mkdir left them (the umask applied), the
        // bit added through the directory's descriptor, or by its name
        // without following a link where the descriptor takes no fchmod (an
        // O_PATH one); best effort, as the times of a file are
        SGCL_API static void _sticky(int parent, const std::string& leaf, int dir) noexcept;

        // A file there is replaced, as a file is. A directory is never
        // removed for a link (the link's making then fails, EEXIST): a link
        // checked before might go through it, and a link where it was would
        // turn that link elsewhere
        static void _replace(int parent, const std::string& leaf) noexcept {
            (void)::unlinkat(parent, leaf.c_str(), 0);
        }

        // A name that leaves the directory, or a hard link to a symbolic link
        unexpected<error> _insecure(std::string_view name) const noexcept {
            return unexpected(no_place(errc::insecure_path, string("an entry's path leaves the directory: " + std::string(name))));
        }

        // The error of a call that failed, from errno: a link met on the
        // way (ELOOP: no call here follows one, so the walk's refusal) is
        // errc::insecure_path, anything else the system's code on the path
        // (EXDEV among them: a hard link across file systems)
        SGCL_API unexpected<error> _fail(const char* op, std::string_view name) const noexcept;

        std::string _root;
        sgcl::io::detail::UniqueFd _dir;
        ArchiveLinks _links;
        sgcl::io::detail::UniqueFd _kept;      // the directory of the last entry, open
        std::string _kept_name;                // its name, the parts joined by '/' ("": the root)
        size_t _kept_depth = 0;                // its parts
        std::string _key;                      // scratch: the name of a directory asked for
        std::vector<std::string_view> _parts;  // scratch: an entry's parts
    };
}
