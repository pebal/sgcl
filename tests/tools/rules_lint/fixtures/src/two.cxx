// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): the unit that holds the bodies of
// sgcl/fixture/two.hxx (the codes of DESIGN 1076) and R4's functions. It does not instantiate TwoQueueState: the call
// of the header's push is R3's through another unit (src/two_user.cxx). Each line with an "expect:" comment says what
// the lint must find on it; a line without one must give nothing.
#include "../sgcl/fixture/two.hxx"

#include <dirent.h>
#include <fcntl.h>
#include <stdexcept>
#include <unistd.h>

namespace sgcl::fixture {
    // ---- S5: the state and its slices -----------------------------------------------------------------------------
    struct two_list::State {
        vector<string> names;
        vector<int> counts;
        slice<const string> kept;
        string text;
        slice<const string> names_slice() const {
            return names.as_slice();   // expect: S5: a method of a state
        }
    };
    two_list::two_list()
    : _s(make_tracked<State>()) {
    }
    slice<const string> two_list::names() const {
        return _s->names.as_slice();   // expect: S5: a public function, its body in src
    }
    slice<const string> two_list::converted() const {
        slice<const string> s = _s->names;
        return s;   // expect: S5: a local made by the conversion, returned
    }
    slice<const int> two_list::counts() const {
        return _s->counts.as_slice();
    }
    slice<const string> two_list::kept() const {
        return _s->kept;
    }
    string_slice two_list::text() const {
        return _s->text.as_slice();
    }

    // ---- R3: arm's body, and a caller in this unit -----------------------------------------------------------------
    namespace {
        void two_fire(void*) {}
    }
    void detail::TwoCore::arm(const tracked_ptr<void>& keep, int64_t now) {
        timer = async::detail::add_timer(time_point(time_point::duration(now)), keep, &two_fire);
    }
    void detail::TwoCore::arm_weak(const weak_ptr<void>& target, int64_t now) {
        timer = async::detail::add_weak_timer(time_point(time_point::duration(now)), target, &two_fire);
    }
    namespace {
        struct TwoLocal {
            weak_ptr<TwoLocal> self;
            detail::TwoCore core;
            void go() {
                core.arm(tracked_ptr<void>(self.lock()), 1);   // expect: R3: handed to arm, whose body this unit holds
            }
            void go_weak() {
                core.arm_weak(weak_ptr<void>(self.lock()), 1);
            }
        };
    }
    void two_local_user() {
        auto p = tracked_ptr<TwoLocal>(make_tracked<TwoLocal>());
        p->self = p;
        p->go();
        p->go_weak();
    }

    // ---- V6: supervisor_error's form before package 1005's D7 ------------------------------------------------------
    two_error::two_error(string child, string error, size_t restarts, int within)
    : _child(std::move(child))
    , _error(std::move(error))
    , _restarts(restarts)
    , _within(within) {
    }

    // ---- V12: the bodies -------------------------------------------------------------------------------------------
    void two_bytes(const char* data, size_t n) { (void)data; (void)n; }
    void two_reason(const char* reason, size_t offset) { (void)reason; (void)offset; }
    void two_raw(const char* p) { (void)reinterpret_cast<const unsigned char*>(p); }
    void two_label(const char* p) {
        string_view v(p);
        (void)v;
    }
    void two_unknown(const char* p) { (void)p; }
    extern "C" void two_c_api(const char* p) { (void)p; }

    // ---- R4 --------------------------------------------------------------------------------------------------------
    namespace {
        // a model of the library's files: a type with close(), opened by a function of the library named open
        struct TwoFile {
            int fd = -1;
            size_t read() { return fd < 0 ? 0 : 1; }
            void close() { fd = -1; }
        };
        struct TwoHolder {
            TwoFile file;
        };
        expected<TwoFile, int> open(int id) {
            if (id < 0) return unexpected(id);
            return TwoFile{id};
        }
        void two_thrower(int x) {
            if (x > 100) throw std::runtime_error("x");
        }
        struct TwoClose {   // a guard made by braces (tar's and zip's extract)
            TwoFile& f;
            ~TwoClose() { f.close(); }
        };
        struct TwoPort {
            int fd;
        };
        TwoPort two_from_fd(int fd) { return TwoPort{fd}; }
        struct TwoLock {
            int n;
        };
        TwoLock two_lock(const TwoFile& f) { return TwoLock{f.fd}; }
        int two_count(int fd) noexcept { return fd; }   // a number: it borrows the descriptor
        struct TwoReader {   // an interface value made at the call (io::reader), a const& parameter
            TwoFile* file;
            TwoReader(TwoFile& f) : file(&f) {}
        };
        size_t two_read_all(const TwoReader& r) { return r.file->read(); }
    }
    void two_may_throw(int x);  // a library function of another unit, not noexcept

    int r4_never(int id) {
        auto f = open(id);   // expect: R4: a path out without close()
        if (!f) return -1;
        size_t n = f->read();
        return int(n);
    }
    int r4_closed(int id) {
        auto f = open(id);
        if (!f) return -1;
        size_t n = f->read();
        f->close();
        return int(n);
    }
    int r4_one_path(int id) {
        auto f = open(id);   // expect: R4: closed on one path, not on the other
        if (!f) return -1;
        size_t n = f->read();
        if (n == 0) return 0;
        f->close();
        return int(n);
    }
    expected<TwoFile, int> r4_returned(int id) {
        auto f = open(id);
        return f;
    }
    void r4_stored(TwoHolder& h, int id) {
        auto f = open(id);
        if (!f) return;
        h.file = std::move(*f);
    }
    void r4_alias(int id) {
        auto f = open(id);
        if (!f) return;
        TwoFile g = *f;
        g.close();
    }
    int r4_descriptor(const char* path) {
        int fd = ::open(path, O_RDONLY);   // expect: R4: a descriptor never closed
        if (fd < 0) return -1;
        char c = 0;
        ssize_t k = ::read(fd, &c, 1);
        return int(k);
    }
    int r4_descriptor_closed(const char* path) {
        int fd = ::open(path, O_RDONLY);
        if (fd == -1) return -1;
        char c = 0;
        ssize_t k = ::read(fd, &c, 1);
        ::close(fd);
        return int(k);
    }
    int r4_fdopendir(const char* path) {
        int fd = ::open(path, O_RDONLY | O_DIRECTORY);
        if (fd < 0) return -1;
        DIR* d = ::fdopendir(fd);
        if (!d) {
            ::close(fd);
            return -1;
        }
        int n = ::readdir(d) ? 1 : 0;
        ::closedir(d);
        return n;
    }
    int r4_opendir(const char* path) {
        DIR* d = ::opendir(path);   // expect: R4: a directory stream never closed
        if (!d) return 0;
        return ::readdir(d) ? 1 : 0;
    }
    int r4_throws(int id) {
        auto f = open(id);   // expect: R4: a throw between open and close, decided
        if (!f) return -1;
        two_thrower(id);
        f->close();
        return 0;
    }
    int r4_may_throw(int id) {
        auto f = open(id);   // expect: R4: a call of another unit's function between open and close, undecided
        if (!f) return -1;
        two_may_throw(id);
        f->close();
        return 0;
    }
    // package 1275: a file whose method another unit holds (io::file's fd(), stat(), read_at()); a call of it on the
    // open file throws only on an empty or moved-from object, which the open local is not
    struct TwoOutFile {
        int fd = -1;
        int number() const;   // not noexcept, its body in another unit
        void close() { fd = -1; }
    };
    expected<TwoOutFile, int> open(const char* name);
    int r4_own_method(const char* name) {
        auto f = open(name);
        if (!f) return -1;
        const int n = f->number();
        f->close();
        return n;
    }
    int r4_own_then_other(const char* name) {
        auto f = open(name);   // expect: R4: another unit's function between open and close, undecided
        if (!f) return -1;
        (void)f->number();
        two_may_throw(1);
        f->close();
        return 0;
    }
    int r4_caught(int id) {
        auto f = open(id);
        if (!f) return -1;
        try {
            two_thrower(id);
        } catch (...) {
            f->close();
            throw;
        }
        f->close();
        return 0;
    }
    int r4_guard(int id) {
        auto f = open(id);
        if (!f) return -1;
        TwoClose close{*f};
        return int(f->read());
    }
    int r4_handed(const char* path) {
        int fd = ::open(path, O_RDONLY);
        if (fd < 0) return -1;
        return two_from_fd(fd).fd;
    }
    int r4_lambda(const char* path) {
        auto enter = [&](int d) { ::close(d); };
        int fd = ::open(path, O_RDONLY);
        if (fd < 0) return -1;
        enter(fd);
        return 0;
    }
    int r4_noexcept(int id) noexcept {   // a throw here ends the program: E4's, no R4 (review D1)
        auto f = open(id);
        if (!f) return -1;
        two_may_throw(id);  // expect: E7: no unit holds the body of the callee (undecided)
        f->close();
        return 0;
    }
    int r4_desc_count(const char* path) {
        int fd = ::open(path, O_RDONLY);   // expect: R4: given to a function returning a number, never closed (review D2)
        if (fd < 0) return -1;
        return two_count(fd);
    }
    size_t r4_borrowed(int id) {
        auto f = open(id);   // expect: R4: read through a temporary reader, never closed (review D2)
        if (!f) return 0;
        return two_read_all(*f);
    }
    int r4_borrowed2(int id) {
        auto f = open(id);   // expect: R4: a temporary reader borrows it, one path leaves it open (review D2)
        if (!f) return -1;
        size_t n = two_read_all(*f);
        if (n == 0) return 0;
        f->close();
        return int(n);
    }
    int r4_lent(int id) {
        auto f = open(id);   // expect: R4: given to two_lock, whose result may hold it: undecided
        if (!f) return -1;
        auto l = two_lock(*f);
        return l.n;
    }
    int r4_lent_other(int id) {
        auto f = open(id);   // expect: R4: a path that never lent it leaks: decided (office's workbook::open)
        if (!f) return -1;
        if (f->read() == 0) return 0;
        auto l = two_lock(*f);
        f->close();
        return l.n;
    }
}
