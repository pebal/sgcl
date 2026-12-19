//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/shared_memory.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/io/shared_memory.h>
#include <sgcl/io/detail/bind.h>   // used_empty
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <src/io/detail/mapped_region_state.h>

#include <cerrno>
#include <cstddef>
#include <string>
#include <string_view>
#include <system_error>

namespace sgcl::inline v1::io {
    auto shared_memory::data() const -> slice<byte> {
        auto& r = _get();
        if (r.size() == 0) {
            return {};
        }
        return slice<byte>(_region, r.begin(), r.begin() + r.size(), sgcl::detail::OutsideOwner{});
    }

    size_t shared_memory::size() const {
        return _get().size();
    }

    auto shared_memory::close() const -> expected<void, error> {
        return _get().close();
    }

    bool shared_memory::is_closed() const {
        return _get().closed();
    }

    auto shared_memory::_get() const -> detail::MappedRegion& {
        if (!_region) [[unlikely]] {
            detail::used_empty("io::shared_memory");
        }
        return *_region;
    }

    namespace detail {
#if (defined(_WIN32))
        expected<shared_memory, error> map_section(win::Handle section, size_t size, const string& name) noexcept {
            void* base = win::MapViewOfFile(section, win::FileMapRead | win::FileMapWrite, 0, 0, size);
            if (!base) {
                auto e = MappedRegion::windows_error("map", name);
                win::CloseHandle(section);
                return fail(e);
            }
            if (size == 0) {
                win::MemoryInfo info{};
                if (win::VirtualQuery(base, reinterpret_cast<::_MEMORY_BASIC_INFORMATION*>(&info), sizeof(info)) == 0) {
                    auto e = MappedRegion::windows_error("map", name);
                    win::UnmapViewOfFile(base);
                    win::CloseHandle(section);
                    return fail(e);
                }
                size = info.region_size;
            }
            return SharedMemoryAccess::make(make_tracked<MappedRegion>(base, size, static_cast<byte*>(base), size, win::InvalidHandle, section, true, true, name));
        }
#endif

#if !(defined(_WIN32))
        expected<shared_memory, error> map_shared(int fd, size_t size, const string& name, bool created) noexcept {
            auto give_back = [&] {
                ::close(fd);
                if (created) {
                    ::shm_unlink(shared_name(name).c_str());
                }
            };
            if (size == 0) {
                return SharedMemoryAccess::make(make_tracked<MappedRegion>(nullptr, 0, nullptr, 0, fd, true, true, name));
            }
            void* base = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (base == MAP_FAILED) {
                auto e = last_error("mmap", name);
                give_back();
                return fail(e);
            }
            return SharedMemoryAccess::make(make_tracked<MappedRegion>(base, size, static_cast<byte*>(base), size, fd, true, true, name));
        }
#endif
    }

    expected<shared_memory, error> shared_memory::create(const string& name, size_t size) noexcept {
#if SGCL_SIMULATION
        if (sim::detail::running()) [[unlikely]] {
            sim::detail::escape("io::shared_memory in a simulation run");
        }
#endif
        if (!detail::valid_shared_name(name)) {
            return detail::bad_shared_name("create", name);
        }
        if (size == 0) {
            return detail::fail(error(error_code(EINVAL, std::generic_category()), "create", name));   // mmap maps nothing of 0 bytes
        }
#if defined(_WIN32)
        auto n = detail::shared_name(name);
        uint64_t s = size;
        win::Handle section = win::CreateFileMappingW(win::InvalidHandle, nullptr, win::PageReadwrite, win::Dword(s >> 32), win::Dword(s), n.c_str());
        if (!section) {
            return detail::fail(detail::MappedRegion::windows_error("create", name));
        }
        if (win::GetLastError() == win::ErrorAlreadyExists) {
            win::CloseHandle(section);
            return detail::fail(error(error_code(EEXIST, std::generic_category()), "create", name));
        }
        return detail::map_section(section, size, name);
#else
        auto n = detail::shared_name(name);
        int fd = ::shm_open(n.c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);   // FD_CLOEXEC set by shm_open itself (POSIX); macOS refuses the flag
        if (fd < 0) {
            return detail::fail(last_error("create", name));
        }
        if (::ftruncate(fd, off_t(size)) != 0) {
            auto e = last_error("create", name);
            ::close(fd);
            ::shm_unlink(n.c_str());
            return detail::fail(e);
        }
        return detail::map_shared(fd, size, name, true);
#endif
    }

    expected<shared_memory, error> shared_memory::open(const string& name) noexcept {
#if SGCL_SIMULATION
        if (sim::detail::running()) [[unlikely]] {
            sim::detail::escape("io::shared_memory in a simulation run");
        }
#endif
        if (!detail::valid_shared_name(name)) {
            return detail::bad_shared_name("open", name);
        }
#if defined(_WIN32)
        auto n = detail::shared_name(name);
        win::Handle section = win::OpenFileMappingW(win::FileMapRead | win::FileMapWrite, 0, n.c_str());
        if (!section) {
            return detail::fail(detail::MappedRegion::windows_error("open", name));
        }
        return detail::map_section(section, 0, name);
#else
        int fd = ::shm_open(detail::shared_name(name).c_str(), O_RDWR, 0);
        if (fd < 0) {
            return detail::fail(last_error("open", name));
        }
        struct ::stat st;
        if (::fstat(fd, &st) != 0) {
            auto e = last_error("open", name);
            ::close(fd);
            return detail::fail(e);
        }
        if (st.st_uid != ::geteuid()) {
            // another user's object under the name (made 0666 by them):
            // never mapped, since they could feed the data or truncate it
            // under the mapping (SIGBUS); create makes ours 0600 (audit
            // io-slog 21)
            ::close(fd);
            return detail::fail(error(error_code(EACCES, std::system_category()), "open", name));
        }
        return detail::map_shared(fd, size_t(st.st_size), name, false);
#endif
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        bool valid_shared_name(std::string_view name) noexcept {
            if (name.empty()) {
                return false;
            }
            for (size_t i = 0; i < name.size(); ++i) {
                char c = name.data()[i];
                if (c == '/' || c == '\\' || c == '\0') {
                    return false;
                }
            }
            return true;
        }
    }

    expected<void, error> shared_memory::remove(string_view name) noexcept {
        if (!detail::valid_shared_name(name)) {
            return detail::bad_shared_name("remove", string(name));
        }
#if defined(_WIN32)
        return {};
#else
        if (::shm_unlink(detail::shared_name(name).c_str()) != 0) {
            return detail::fail(last_error("remove", string(name)));
        }
        return {};
#endif
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
#if !(defined(_WIN32))
        std::string shared_name(std::string_view name) noexcept {
            std::string n = "/";
            n.append(name.data(), name.size());
            return n;
        }
#endif
    }
}
