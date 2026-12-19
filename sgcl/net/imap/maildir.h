//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/family.h>
#include <sgcl/net/imap/backend.h>
#include <sgcl/net/imap/error.h>
#include <sgcl/net/imap/types.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/lock.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <vector>
#include <sys/stat.h>

// Mail in Maildir directories (the format of qmail and Courier, Maildir++
// folders): a user's INBOX is <root>/<user>/ with cur/, new/ and tmp/, a
// folder "a/b" is <root>/<user>/.a.b/ (the names in modified UTF-7, a "."
// inside a name written "&AC4-"); a message is a file of its own, its flags
// in its name after ":2," (D F R S T, keywords as the letters a to z mapped
// by sgcl-keywords), delivered through tmp/ and renamed into place, so
// that a delivery never shows half a message and needs no lock. What IMAP
// adds is in each folder's sgcl-uidlist: UIDVALIDITY, the next UID, the
// highest mod-sequence, and per message its UID, mod-sequence and flags as
// last seen; rewritten whole through a temporary file and a rename, under
// an flock of sgcl-uidlist.lock, so that two processes (two servers, a
// delivery agent and a server) keep it consistent. Files that come into
// new/ or cur/ from outside (an MTA's delivery, another program's) get
// their UIDs when the folder is next read; files gone are expunged; a
// flag changed by a rename gets a new mod-sequence.
namespace sgcl::inline v1::net::imap {
    namespace detail {
        struct MdMessage {
            uint32_t uid = 0;
            uint64_t modseq = 1;
            std::string base;        // the name before ":2,"
            std::string letters;     // the flags as the file name has them (sorted)
            bool in_new = false;
            uint64_t size = 0;
            int64_t mtime = 0;
        };

        struct MdStamp {
            int64_t uidlist = -1;
            int64_t uidlist_size = -1;
            int64_t cur = -1;
            int64_t fresh = -1;      // new/

            bool operator==(const MdStamp&) const = default;
        };

        SGCL_API MdStamp stamp_of(const std::string& dir) noexcept;

        // A folder's revision: its stamp as one number (never 0)
        SGCL_API uint64_t revision_of(const MdStamp& s) noexcept;

        // A message's size with CRLF line ends counted from its file (a
        // name without ",W="), kept while the file is the one counted
        struct MdSize {
            uint64_t inode = 0;
            int64_t mtime = 0;       // ns
            uint64_t bytes = 0;      // the file's
            uint64_t size = 0;       // with CRLF
        };

        struct MdFolder {
            std::mutex m;
            std::string path;        // the folder's directory
            bool loaded = false;
            uint32_t validity = 0;
            uint32_t next = 1;
            uint64_t modseq = 1;
            std::vector<MdMessage> msgs;          // ascending UIDs
            std::vector<std::string> keywords;    // index = letter - 'a'
            MdStamp stamp;
            // the sizes counted from files, by base: sgcl-uidlist keeps no
            // size, and a file from outside (an MTA's, LF line ends, ",S="
            // its own size) read again at each sync gave the size of its
            // name, not the one IMAP sends
            std::unordered_map<std::string, MdSize, sgcl::detail::KeyedHash, std::equal_to<>> sizes;
            // the holds of it that are out (MdFolderHold), under the backend's lock: the cache drops only a
            // folder nobody holds, and a forgotten one is freed by its last hold
            size_t holders = 0;
            bool forgotten = false;

            SGCL_API MdMessage* find(uint32_t uid) noexcept;
        };

        // Whether a directory holds no message: no entry but those whose
        // name starts with "." (as a folder's listing passes them over: a
        // .DS_Store is no delivery); one that cannot be read counts as not
        // empty
        SGCL_API bool dir_empty(const std::string& dir) noexcept;

        // A folder's revision around a change made under its lock: before,
        // read before the change's sync (a delivery not yet taken in moves
        // it), and after, read at the change's end. After is 0 when
        // anything but the change itself moved the folder: the sync took
        // something in (the stamp moved between before and the sync's end),
        // or new/ is not empty at the end or its time moved (another
        // program delivered during the change, which takes no lock); the
        // folder's cache is then made to read the folder again (its stamp
        // may have taken the delivery in unread), and the server reads it
        struct MdSpan {
            MdStamp first;
            uint64_t before = 0;
            int64_t fresh = -1;
            bool moved = false;

            SGCL_API explicit MdSpan(const std::string& dir) noexcept;

            // after the sync: whether it took anything in, and new/ as the
            // change leaves it (it writes nothing there)
            SGCL_API void synced(const std::string& dir) noexcept;

            SGCL_API uint64_t after(const std::string& dir, MdFolder& f) const noexcept;
        };

        struct MdUser {
            crypto::secret_text password;   // the password itself, in the form that zeroes its bytes; kept in memory only, never written to the Maildir (DESIGN 761 Q8: a verifier in a package of its own)
            bool has_password = false;
            uint64_t storage_limit = 0;
            uint64_t message_limit = 0;
        };

        struct MaildirState;   // src/net/imap/maildir_state.h (the library's alone)

        // A folder's index held for a call (the backend's _folder): plain memory of one owner, the backend's cache
        // (or, once forgotten while held, its list of those), counted while a hold is out. Move-only, on the
        // stack of the call; the hold's end gives the count back under the backend's lock
        class MdFolderHold {
        public:
            SGCL_API MdFolderHold(tracked_ptr<MaildirState> s, MdFolder* f) noexcept;
            SGCL_API MdFolderHold(MdFolderHold&& o) noexcept;

            MdFolderHold(const MdFolderHold&) = delete;
            MdFolderHold& operator=(const MdFolderHold&) = delete;
            MdFolderHold& operator=(MdFolderHold&&) = delete;

            SGCL_API ~MdFolderHold();

            MdFolder* operator->() const noexcept {
                return _f;
            }

            MdFolder& operator*() const noexcept {
                return *_f;
            }

        private:
            tracked_ptr<MaildirState> _s;
            MdFolder* _f = nullptr;
        };

        SGCL_API int64_t mtime_ns(const struct stat& st) noexcept;

        inline io::error sys_error(int e, const char* op, const std::string& path) noexcept {
            return io::error(error_code(e, std::system_category()), op, string(path));
        }

        // A lock of a folder across processes: the whole lock file locked
        // (io::lock_file, flock), as other programs of a Maildir lock it
        class MdLock {
        public:
            explicit MdLock(const std::string& folder) noexcept
            : MdLock(folder, "sgcl-uidlist.lock") {
            }

            // the lock file `name` of a directory (a user's: the UIDVALIDITY
            // counter's)
            SGCL_API MdLock(const std::string& dir, const char* name) noexcept;

            // unlocked and the descriptor given back now, not when the
            // collector finds the file
            SGCL_API ~MdLock();

            MdLock(const MdLock&) = delete;
            MdLock& operator=(const MdLock&) = delete;

            bool ok() const noexcept {
                return (bool)_held;
            }

            // Why the lock was not taken (the lock file not opened, not
            // locked): a folder whose uid list is written without it may
            // give one UID to two messages (two processes each counting
            // from the same next)
            io::error failure() const {
                return _failure ? *_failure : io::error(std::make_error_code(std::errc::no_lock_available), "lock", string("sgcl-uidlist.lock"));
            }

        private:
            io::file_lock _held;
            optional<io::error> _failure;
        };

        // The size of a text with every bare LF made CRLF, without making it
        SGCL_API uint64_t crlf_size(std::string_view s) noexcept;

        // The CRLF size of a file (crlf_size of its bytes), read in pieces:
        // a message of any size counted with no copy of it kept
        SGCL_API bool crlf_size_of_file(const std::string& path, uint64_t& size);

        // A file read whole: 0, or the errno of the open or the read
        // (ENOENT: there is none)
        SGCL_API int read_file_or_errno(const std::string& path, std::string& out);

        inline bool read_file(const std::string& path, std::string& out) {
            return read_file_or_errno(path, out) == 0;
        }

        // A file written whole: to a temporary name, flushed (`full`: to the
        // medium, past the drive's cache, io's full_sync), renamed over; 0
        // or the errno of the step that failed (the temporary file removed)
        SGCL_API int write_file(const std::string& path, std::string_view data, bool sync, bool full = false);

        // A user's Maildir from one of its folders' directories ("<user>"
        // for INBOX, "<user>/.a.b" for a folder)
        SGCL_API std::string user_dir_of(const std::string& folder);

        // A new UIDVALIDITY for a folder of a user: max(now, last + 1), last
        // the one given before to any folder of the user, kept in the
        // user's sgcl-uidvalidity and read and written under its own lock
        // (sgcl-uidvalidity.lock: other processes on the same Maildir).
        // Strictly greater than every one given since the file was made,
        // so a folder deleted and made again, by whatever process in the
        // same second, never has one of those again. Refused: past 32 bits
        // (errc::limit), a record that cannot be read or does not read as
        // a number (errc::cannot: falling back to the clock could give an
        // old one again), the lock's error, the write's
        SGCL_API expected<uint32_t, io::error> next_uid_validity(const std::string& user_dir) noexcept;

        SGCL_API void fsync_dir(const std::string& path) noexcept;

        SGCL_API bool is_dir(const std::string& path) noexcept;

        SGCL_API int make_maildir(const std::string& path) noexcept;

        SGCL_API void list_dir(const std::string& path, std::vector<std::string>& out);

        // A name of a new message file: unique across the machine's
        // deliveries (the Maildir spec: time, microseconds, the pid, a count,
        // the host), with Courier's ",S=" size (the file's) and Dovecot's
        // ",W=" (with CRLF line ends, what IMAP counts), so that the size
        // is read from the name
        SGCL_API std::string unique_base(uint64_t size, uint64_t crlf);

        // The flags of the name as the store's (system flags, keywords)
        SGCL_API vector<string> md_flags(std::string_view letters, const std::vector<std::string>& keywords);

        // The letters of flags (keywords given letters, new ones added to
        // the list); false past 26 keywords
        SGCL_API bool md_letters(const vector<string>& flags, std::vector<std::string>& keywords, bool& keywords_changed, std::string& out);

        // CRLF for every line end (an MTA's files have LF alone)
        SGCL_API std::string crlf(std::string_view s);
    }

    namespace detail {
        // A backend made of a maildir_backend binds its state: the table
        // made by the library where the state is complete
        template<>
        SGCL_API const BackendTable& backend_table<MaildirState>() noexcept;
    }

    // Mail in Maildir directories, durable, without a database: each user's
    // Maildir under the root (<root>/<user>/), folders as Maildir++'s
    // .Name directories (see the namespace's comment for the files). A
    // handle of one word: copies share the state; safe from many threads
    // and next to other processes using the same directories (another
    // server, a delivery agent writing into new/).
    class maildir_backend {
    public:
        using families = sgcl::families<net::family::imap_backend>;

        // The users' Maildirs under root (made when missing); the root is
        // read and copied into the handle's plain state (DESIGN 972)
        SGCL_API explicit maildir_backend(string_view root);
        // A null pointer is no directory: refused at compile time
        maildir_backend(std::nullptr_t) = delete;

        // A user's Maildir made (with its INBOX) and the password the
        // server's LOGIN checks when it has no check_password of its own:
        // copied into this handle's crypto::secret_text (a user already
        // there gets it, the one kept before zeroed), never written to disk;
        // a literal and a string both pass; empty: no password. The user's
        // name is read and copied into the handle's plain state
        SGCL_API expected<void, io::error> add_user(string_view user, string_view password = {}) const;

        // Limits of a user's mail (KiB, messages; 0 none), kept by this
        // handle; an append past one is errc::over_quota
        SGCL_API void set_quota(string_view user, uint64_t storage_kib, uint64_t messages) const;

        // The directory of a mailbox ("INBOX" the user's Maildir); empty
        // for a user's name that is not one of a directory and for a
        // mailbox name that is not one of a folder
        SGCL_API string path(string_view user, string_view mailbox) const;

        // --- what a server asks (memory_backend's methods, the same rules) ---
        // Every text is read for the call and written to the disk, none
        // kept: each a string_view (DESIGN 972)

        SGCL_API bool authenticate(string_view user, string_view password) const;

        SGCL_API expected<vector<list_entry>, io::error> mailboxes(string_view user) const;

        SGCL_API expected<void, io::error> create(string_view user, string_view name, string_view special_use) const;

        SGCL_API expected<void, io::error> remove(string_view user, string_view name) const;

        SGCL_API expected<void, io::error> rename(string_view user, string_view from, string_view to) const;

        SGCL_API expected<void, io::error> subscribe(string_view user, string_view name, bool on) const;

        [[nodiscard]] SGCL_API expected<mailbox_contents, io::error> open(string_view user, string_view name) const;

        // The folder's UIDVALIDITY (the folder read when the list is not
        // as it was)
        SGCL_API expected<uint32_t, io::error> uid_validity(string_view user, string_view name) const;

        // A number that moves with every change of the folder's files
        SGCL_API uint64_t revision(string_view user, string_view name) const;

        SGCL_API expected<string, io::error> read(string_view user, string_view name, uint32_t uid) const;

        // A message delivered: written into tmp/ (flushed to disk), renamed
        // into cur/ with its flags, given its UID; safe beside other
        // deliveries and servers (`mail.append("alice", "INBOX", text)` in
        // an SMTP server's handler)
        SGCL_API expected<stored_message, io::error> append(string_view user, string_view name, string_view message, const vector<string>& flags = {},
                                                   const time::datetime& date = time::datetime::from_unix(time::now().unix_seconds(), time::zone::utc())) const;

        // uid_validity (0: any): the UIDVALIDITY the UIDs are of; a folder
        // of another (deleted or renamed and made again since) is left as
        // it is, errc::validity_changed
        SGCL_API expected<change_result, io::error> store(string_view user, string_view name, const vector<flag_update>& changes, uint32_t uid_validity = 0) const;

        // uid_validity (0: any): the UIDVALIDITY the UIDs are of; a folder
        // of another (deleted or renamed and made again since) is left as
        // it is, errc::validity_changed
        SGCL_API expected<change_result, io::error> expunge(string_view user, string_view name, const vector<uint32_t>& uids, uint32_t uid_validity = 0) const;

        // The messages copied by hard links (a copy where a link cannot be
        // made), their flags and dates kept; uid_validity (0: any): the
        // source's UIDVALIDITY the UIDs are of; a source of another (deleted
        // or renamed and made again since) copies nothing,
        // errc::validity_changed
        SGCL_API expected<vector<stored_message>, io::error> copy(string_view user, string_view from, const vector<uint32_t>& uids, string_view to,
                                                         uint32_t uid_validity = 0) const;

        SGCL_API expected<imap::quota, io::error> quota(string_view user) const;

        // The same store (state identity): a copy equals its original, two
        // backends of one root made apart are two stores
        friend bool operator==(const maildir_backend& a, const maildir_backend& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::WatchAccess;

        SGCL_API void _watch(const detail::Watcher& w) const;

        SGCL_API std::string _user_dir(string_view user) const;

        SGCL_API std::string _folder_dir(string_view user, string_view name) const;

        // Whether folders under the name exist (a parent never made itself)
        SGCL_API bool _has_children(string_view user, string_view name) const;

        SGCL_API static uint64_t _count() noexcept;

        SGCL_API detail::MdFolderHold _folder(const std::string& dir) const;

        SGCL_API void _forget(const std::string& dir) const;

        SGCL_API std::vector<std::string> _subscriptions(const std::string& user_dir) const;

        SGCL_API expected<void, io::error> _check_quota(string_view user, uint64_t messages, uint64_t bytes) const;

        // Whether the folder's cache matches its files (the stamps of the
        // uidlist, cur/ and new/ as when it was last read)
        static bool _fresh(detail::MdFolder& f) {
            return f.loaded && detail::stamp_of(f.path) == f.stamp;
        }

        // A mailbox name a method may take: INBOX, or levels parted by "/"
        // with no control character, in UTF-8 ("" would be the user's own
        // directory, "/x" one of the backend's own: a folder being deleted)
        SGCL_API static bool _name_ok(string_view name) noexcept;

        // A user's name that is not one of a directory ("../x", "a/b", a
        // control character): refused by every method before a path is
        // made of it. The server hands over the name a login took, and a
        // check_password or check_token of a program's own may take any name
        static io::error _bad_user(const char* op, string_view user) {
            return detail::imap_error(errc::cannot, op, string(user));
        }

        SGCL_API static void _write_keywords(const std::string& dir, const std::vector<std::string>& keywords);

        SGCL_API static expected<void, io::error> _write_uidlist(detail::MdFolder& f, const std::vector<std::string>& tried = {});

        // The folder's stamp taken as the one its cache holds; a message
        // in new/ then that the sync did not try (another program's
        // delivery since the listing, its time in the stamp) makes the next
        // sync read the folder all the same. One it tried and could not
        // move, or a new/ that cannot be opened for a lasting reason (not
        // there, not readable, a loop), does not: it would make every read a
        // full one (a change still reads the folder again once, its revision
        // after 0); a new/ not opened for a passing reason (no descriptors or
        // memory left) does
        SGCL_API static void _take_stamp(detail::MdFolder& f, const std::vector<std::string>& tried = {});

        // The folder read again under its lock: the uidlist, the keywords,
        // the files of new/ (moved into cur/) and cur/; UIDs for files the
        // list does not know, files gone dropped, flags changed by a rename
        // given a new mod-sequence; the list written when anything
        // differed. Without the lock (its file could not be opened or
        // locked) a folder whose list must change is an error, the lock's:
        // two processes giving UIDs from the same next give one UID to two
        // messages; a folder as its list has it is read all the same (a
        // read-only Maildir)
        SGCL_API static expected<void, io::error> _sync(detail::MdFolder& f, const detail::MdLock& lock);

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT maildir_backend(sgcl::detail::FromWord, const tracked_ptr<detail::MaildirState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::MaildirState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::MaildirState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::MaildirState> _s;
    };
}

namespace sgcl::inline v1::io::detail {
    // A backend made of a maildir_backend binds its state (bind.h)
    template<>
    struct ValueHandle<net::imap::maildir_backend> : net::imap::detail::StoreHandle<net::imap::maildir_backend> {};
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::imap::maildir_backend) == 8);
    static_assert(alignof(sgcl::net::imap::maildir_backend) == 8);
}
#endif
// ABI layout end
