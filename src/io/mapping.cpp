//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/mapping.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/mapping.h>
#include <src/io/detail/c_text.h>
#include <sgcl/io/detail/bind.h>   // used_empty
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <src/io/detail/mapped_region_state.h>

#include <cassert>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::io {
    auto mapping::data() const -> slice<const byte> {
        auto& r = _get();
        if (r.size() == 0) {
            return {};
        }
        return slice<const byte>(_region, r.begin(), r.begin() + r.size(), sgcl::detail::OutsideOwner{});
    }

    auto mapping::writable_data() const -> slice<byte> {
        auto& r = _get();
        assert(r.writable() && "writable_data() of a read-only io::mapping");
        if (!r.writable() || r.size() == 0) {
            return {};
        }
        return slice<byte>(_region, r.begin(), r.begin() + r.size(), sgcl::detail::OutsideOwner{});
    }

    size_t mapping::size() const {
        return _get().size();
    }

    auto mapping::flush() const -> expected<void, error> {
        return _get().flush();
    }

    auto mapping::close() const -> expected<void, error> {
        return _get().close();
    }

    bool mapping::is_closed() const {
        return _get().closed();
    }

    auto mapping::_get() const -> detail::MappedRegion& {
        if (!_region) [[unlikely]] {
            detail::used_empty("io::mapping");
        }
        return *_region;
    }

    namespace detail {
#if (defined(_WIN32))
        expected<void, error> map_handle(win::Handle file, bool owns, const map_options& o, const string& name, tracked_ptr<MappedRegion>& out) noexcept {
            auto give_back = [&] {
                if (owns) {
                    win::CloseHandle(file);
                }
            };
            long long file_size = 0;
            if (!win::GetFileSizeEx(file, reinterpret_cast<::_LARGE_INTEGER*>(&file_size))) {
                auto e = MappedRegion::windows_error("map", name);
                give_back();
                return fail(e);
            }
            auto length = map_range(uint64_t(file_size), o, name);
            if (!length) {
                give_back();
                return fail(length);
            }
            win::Handle kept = owns ? file : win::InvalidHandle;
            if (*length == 0) {
                out = make_tracked<MappedRegion>(nullptr, 0, nullptr, 0, kept, nullptr, o.writable, o.shared, name);
                return {};
            }
            uint64_t aligned = o.offset & ~uint64_t(win::AllocationGranularity - 1);
            size_t mapped = size_t(o.offset - aligned + *length);
            win::Dword protect = !o.writable ? win::PageReadonly : o.shared ? win::PageReadwrite : win::PageWritecopy;
            win::Dword access = !o.writable ? win::FileMapRead : o.shared ? win::FileMapWrite : win::FileMapCopy;
            win::Handle section = win::CreateFileMappingW(file, nullptr, protect, 0, 0, nullptr);
            if (!section) {
                auto e = MappedRegion::windows_error("map", name);
                give_back();
                return fail(e);
            }
            void* base = win::MapViewOfFile(section, access, win::Dword(aligned >> 32), win::Dword(aligned), mapped);
            if (!base) {
                auto e = MappedRegion::windows_error("map", name);
                win::CloseHandle(section);
                give_back();
                return fail(e);
            }
            byte* data = static_cast<byte*>(base) + (o.offset - aligned);
            out = make_tracked<MappedRegion>(base, mapped, data, size_t(*length), kept, section, o.writable, o.shared, name);
            return {};
        }
#endif

#if !(defined(_WIN32))
        expected<tracked_ptr<MappedRegion>, error> map_fd(int fd, const map_options& o, const string& name) noexcept {
            struct ::stat st;
            if (::fstat(fd, &st) != 0) {
                auto e = last_error("map", name);
                ::close(fd);
                return fail(e);
            }
            auto length = map_range(uint64_t(st.st_size), o, name);
            if (!length) {
                ::close(fd);
                return fail(length);
            }
            if (*length == 0) {
                return make_tracked<MappedRegion>(nullptr, 0, nullptr, 0, fd, o.writable, o.shared, name);
            }
            uint64_t page = uint64_t(::sysconf(_SC_PAGESIZE));
            uint64_t aligned = o.offset & ~(page - 1);
            size_t mapped = size_t(o.offset - aligned + *length);
            int prot = o.writable ? PROT_READ | PROT_WRITE : PROT_READ;
            int flags = o.writable && o.shared ? MAP_SHARED : MAP_PRIVATE;
            void* base = ::mmap(nullptr, mapped, prot, flags, fd, off_t(aligned));
            if (base == MAP_FAILED) {
                auto e = last_error("mmap", name);
                ::close(fd);
                return fail(e);
            }
            byte* data = static_cast<byte*>(base) + (o.offset - aligned);
            return make_tracked<MappedRegion>(base, mapped, data, size_t(*length), fd, o.writable, o.shared, name);
        }
#endif
    }

    expected<mapping, error> map(const string& path, const map_options& options) noexcept {
        if (io::detail::nul_inside(path.as_string_view())) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return io::detail::nul_refused("open", path.as_string_view());
        }
#if SGCL_SIMULATION
        if (sim::detail::running()) [[unlikely]] {
            sim::detail::escape("io::map: a mapping bypasses the simulated disk");
        }
#endif
#if defined(_WIN32)
        auto name = win::wide<std::wstring>(path.data(), int(path.size()));
        win::Dword access = win::GenericRead | (options.writable && options.shared ? win::GenericWrite : 0);
        win::Handle h = win::CreateFileW(name.c_str(), access, win::FileShareRead | win::FileShareWrite | win::FileShareDelete, nullptr, win::OpenExisting, win::FileAttributeNormal, nullptr);
        if (h == win::InvalidHandle) {
            return detail::fail(detail::MappedRegion::windows_error("open", path));
        }
        tracked_ptr<detail::MappedRegion> r;
        if (auto m = detail::map_handle(h, true, options, path, r); !m) {
            return detail::fail(m);
        }
        return detail::MappingAccess::make(std::move(r));
#else
        int f = O_CLOEXEC | (options.writable && options.shared ? O_RDWR : O_RDONLY);
        int fd;
        do {
            fd = ::open(path.c_str(), f);
        } while (fd < 0 && errno == EINTR);
        if (fd < 0) {
            return detail::fail(last_error("open", path));
        }
        auto r = detail::map_fd(fd, options, path);
        if (!r) {
            return detail::fail(r);
        }
        return detail::MappingAccess::make(std::move(*r));
#endif
    }

    expected<mapping, error> map(const file& f, const map_options& options) {
        detail::check_empty(f);   // an empty file: logic_error at the call (DESIGN 780)
#if SGCL_SIMULATION
        if (sim::detail::running()) [[unlikely]] {
            sim::detail::escape("io::map: a mapping bypasses the simulated disk");
        }
#endif
#if defined(_WIN32)
        long long h = win::_get_osfhandle(f.fd());
        if (h == -1) {
            return detail::fail(error(errc::closed, "map", f.path()));
        }
        tracked_ptr<detail::MappedRegion> r;
        if (auto m = detail::map_handle(reinterpret_cast<win::Handle>(h), false, options, f.path(), r); !m) {
            return detail::fail(m);
        }
        return detail::MappingAccess::make(std::move(r));
#else
        int fd = -1;
        int failed = 0;   // the dup made with the descriptor held: never of a stranger's file that took its number (audit io-slog 19)
        if (!detail::FileAccess::with_fd(f, [&](int held) noexcept {
                fd = ::fcntl(held, F_DUPFD_CLOEXEC, 0);
                failed = fd < 0 ? errno : 0;
            })) {
            return detail::fail(error(errc::closed, "map", f.path()));
        }
        if (fd < 0) {
            return detail::fail(error(error_code(failed, std::system_category()), "map", f.path()));
        }
        auto r = detail::map_fd(fd, options, f.path());
        if (!r) {
            return detail::fail(r);
        }
        return detail::MappingAccess::make(std::move(*r));
#endif
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        expected<uint64_t, error> map_range(uint64_t file_size, const map_options& o, const string& name) noexcept {
            uint64_t length = o.length ? o.length : (o.offset <= file_size ? file_size - o.offset : 0);
            if (o.offset > file_size || length > file_size - o.offset) {
                return fail(error(error_code(EINVAL, std::generic_category()), "map", name));   // a range past the end: an error, the file never extended
            }
            if (length > uint64_t(SIZE_MAX)) {
                return fail(error(error_code(EFBIG, std::generic_category()), "map", name));
            }
            return length;
        }
    }
}

namespace sgcl::inline v1::io {
    expected<mapping, error> map(const string& path) noexcept {
        return map(path, map_options{});
    }
}
