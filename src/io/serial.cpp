//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/serial.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/posix_serial.h>
#include <sgcl/io/detail/posix_tty.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/path.h>
#include <sgcl/io/serial.h>
#include <src/io/detail/c_text.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <sgcl/core/detail/park.h>

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <system_error>
#include <thread>
#include <utility>

namespace sgcl::inline v1::io {
    namespace detail {
        expected<void, error> configure_serial(int fd, const serial_options& o, const string& path) noexcept {
            namespace t = tty;
            if (o.data_bits < 5 || o.data_bits > 8 || (o.stop_bits != 1 && o.stop_bits != 2) || o.baud == 0) {
                return fail(error(std::make_error_code(std::errc::invalid_argument), "configure", path));
            }
            if ((o.parity == parity::mark || o.parity == parity::space) && t::StickParity == 0) {
                return fail(error(std::make_error_code(std::errc::not_supported), "configure", path));
            }
            t::Termios tio;
            if (t::sgcl_tcgetattr(fd, &tio) != 0) {
                return fail(last_error("configure", path));
            }
            tio.c_iflag &= ~(t::IgnoreBreak | t::BreakInterrupt | t::MarkParity | t::StripInput | t::NewlineToReturn | t::IgnoreReturn |
                             t::ReturnToNewline | t::OutputFlowControl | t::InputFlowControl | t::AnyRestarts | t::CheckParity | t::IgnoreParity);
            tio.c_oflag &= ~t::PostProcess;
            tio.c_lflag &= ~(t::Echo | t::EchoNewline | t::Canonical | t::Signals | t::Extended);
            tio.c_cflag &= ~(t::CharacterSize | t::ParityEnable | t::OddParity | t::TwoStopBits | t::HardwareFlow | t::StickParity);
            tio.c_cflag |= t::Local | t::Receiver;
            static constexpr t::Flag sizes[] = {t::CharacterSize5, t::CharacterSize6, t::CharacterSize7, t::CharacterSize8};
            tio.c_cflag |= sizes[o.data_bits - 5];
            if (o.stop_bits == 2) {
                tio.c_cflag |= t::TwoStopBits;
            }
            switch (o.parity) {
                case parity::none: break;
                case parity::odd: tio.c_cflag |= t::ParityEnable | t::OddParity; tio.c_iflag |= t::CheckParity; break;
                case parity::even: tio.c_cflag |= t::ParityEnable; tio.c_iflag |= t::CheckParity; break;
                case parity::mark: tio.c_cflag |= t::ParityEnable | t::OddParity | t::StickParity; tio.c_iflag |= t::CheckParity; break;
                case parity::space: tio.c_cflag |= t::ParityEnable | t::StickParity; tio.c_iflag |= t::CheckParity; break;
            }
            if (o.flow == flow_control::hardware) {
                tio.c_cflag |= t::HardwareFlow;
            } else if (o.flow == flow_control::software) {
                tio.c_iflag |= t::OutputFlowControl | t::InputFlowControl;
            }
            tio.c_cc[t::MinimumIndex] = 1;
            tio.c_cc[t::TimeIndex] = 0;
            t::Speed code = 0;
            const bool standard = t::speed_code(o.baud, code);
#if defined(__linux__)
            if (!standard) {
                return fail(error(std::make_error_code(std::errc::invalid_argument), "configure", path));
            }
#endif
            (void)standard;
            (void)t::sgcl_cfsetispeed(&tio, code);
            (void)t::sgcl_cfsetospeed(&tio, code);
            if (t::sgcl_tcsetattr(fd, t::Now, &tio) != 0) {
#if defined(__APPLE__)
                // a rate termios takes for no B constant: the termios with
                // the speed it had, then IOSSIOSPEED, the documented way
                // (IOKit/serial/ioss.h) to any rate the driver can
                t::Termios old;
                if (t::sgcl_tcgetattr(fd, &old) != 0) {
                    return fail(last_error("configure", path));
                }
                tio.c_ispeed = old.c_ispeed;
                tio.c_ospeed = old.c_ospeed;
                if (t::sgcl_tcsetattr(fd, t::Now, &tio) != 0) {
                    return fail(last_error("configure", path));
                }
                t::Speed rate = o.baud;
                if (t::sgcl_ioctl(fd, t::SetSpeed, &rate) != 0) {
                    return fail(last_error("configure", path));
                }
#else
                return fail(last_error("configure", path));
#endif
            }
            return {};
        }
    }

    auto serial_port::configure(const serial_options& o) noexcept -> expected<void, error> {
        expected<void, error> r;
        if (!_held([&](int fd) noexcept { r = detail::configure_serial(fd, o, _path()); })) {
            return detail::fail(error(errc::closed, "configure", _path()));
        }
        return r;
    }

    auto serial_port::modem_status() const noexcept -> expected<modem_lines, error> {
        int bits = 0;
        int failed = 0;
        if (!_held([&](int fd) noexcept { failed = detail::tty::sgcl_ioctl(fd, detail::tty::GetModemLines, &bits) != 0 ? errno : 0; })) {
            return detail::fail(error(errc::closed, "modem_status", _path()));
        }
        if (failed != 0) {
            return detail::fail(error(error_code(failed, std::system_category()), "modem_status", _path()));
        }
        namespace t = detail::tty;
        return modem_lines{bool(bits & t::LineCts), bool(bits & t::LineDsr), bool(bits & t::LineCd), bool(bits & t::LineRi),
                           bool(bits & t::LineDtr), bool(bits & t::LineRts)};
    }

    auto serial_port::send_break(duration d) noexcept -> expected<void, error> {
        namespace t = detail::tty;
        int failed = 0;   // the descriptor held across the break: the clear reaches the line the set reached
        if (!_held([&](int fd) noexcept {
                if (t::sgcl_ioctl(fd, t::SetBreak) != 0) {
                    failed = errno;
                    return;
                }
                sgcl::detail::parked([&] { std::this_thread::sleep_for(std::chrono::nanoseconds(d.nanoseconds())); });
                failed = t::sgcl_ioctl(fd, t::ClearBreak) != 0 ? errno : 0;
            })) {
            return detail::fail(error(errc::closed, "send_break", _path()));
        }
        if (failed != 0) {
            return detail::fail(error(error_code(failed, std::system_category()), "send_break", _path()));
        }
        return {};
    }

    auto serial_port::drain() noexcept -> expected<void, error> {
        int failed = 0;
        if (!_held([&](int fd) noexcept {
                while (detail::tty::sgcl_tcdrain(fd) != 0) {
                    if (errno != EINTR) {
                        failed = errno;
                        return;
                    }
                }
            })) {
            return detail::fail(error(errc::closed, "drain", _path()));
        }
        if (failed != 0) {
            return detail::fail(error(error_code(failed, std::system_category()), "drain", _path()));
        }
        return {};
    }

    auto serial_port::discard_input() noexcept -> expected<void, error> {
        int failed = 0;
        if (!_held([&](int fd) noexcept { failed = detail::tty::sgcl_tcflush(fd, detail::tty::FlushInput) != 0 ? errno : 0; })) {
            return detail::fail(error(errc::closed, "discard_input", _path()));
        }
        if (failed != 0) {
            return detail::fail(error(error_code(failed, std::system_category()), "discard_input", _path()));
        }
        return {};
    }

    auto serial_port::_line(int bit, bool on, const char* op) noexcept -> expected<void, error> {
        namespace t = detail::tty;
        int failed = 0;
        if (!_held([&](int fd) noexcept { failed = t::sgcl_ioctl(fd, on ? t::SetModemLines : t::ClearModemLines, &bit) != 0 ? errno : 0; })) {
            return detail::fail(error(errc::closed, op, _path()));
        }
        if (failed != 0) {
            return detail::fail(error(error_code(failed, std::system_category()), op, _path()));
        }
        return {};
    }

    expected<serial_port, error> open_serial(const string& path, const serial_options& o) noexcept {
        if (io::detail::nul_inside(path.as_string_view())) [[unlikely]] {   // the system would end it at the NUL (DESIGN 997)
            return io::detail::nul_refused("open_serial", path.as_string_view());
        }
#if SGCL_SIMULATION
        if (sim::detail::running()) [[unlikely]] {
            sim::detail::escape("io::open_serial in a simulation run");
        }
#endif
        int fd = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            return detail::fail(last_error("open", path));
        }
        if (o.exclusive && detail::tty::sgcl_ioctl(fd, detail::tty::Exclusive) != 0) {
            error e = last_error("open", path);
            ::close(fd);
            return detail::fail(std::move(e));
        }
        if (auto c = detail::configure_serial(fd, o, path); !c) {
            ::close(fd);
            return detail::fail(c);
        }
        return serial_port(from_fd(fd, path));
    }

    expected<vector<string>, error> serial_ports() noexcept {
        vector<string> out;
#if defined(__APPLE__)
        auto entries = read_dir("/dev");
        if (!entries) {
            return detail::fail(entries);
        }
        for (const directory_entry& e : *entries) {
            if (e.name.as_string_view().substr(0, 3) == "cu.") {
                out.push_back(io::path::join("/dev", e.name));
            }
        }
#else
        auto entries = read_dir("/sys/class/tty");
        if (!entries) {
            return detail::fail(entries);
        }
        for (const directory_entry& e : *entries) {
            if (exists(io::path::join(e.path, "device"))) {
                out.push_back(io::path::join("/dev", e.name));
            }
        }
#endif
        return out;
    }
}

namespace sgcl::inline v1::io {
    auto serial_port::read(span<byte> buffer) const -> expected<size_t, error> {
        if (!_f) {
            return detail::fail(error(errc::closed, "read"));
        }
        return _f.read(buffer);
    }

    auto serial_port::async_read(const slice<byte>& buffer) const noexcept -> async::task<expected<size_t, error>> {
        if (!_f) {
            return _none("read");
        }
        return _f.async_read(buffer);
    }

    auto serial_port::write(span<const byte> data) const -> expected<size_t, error> {
        if (!_f) {
            return detail::fail(error(errc::closed, "write"));
        }
        return _f.write(data);
    }

    auto serial_port::async_write(const slice<const byte>& data) const noexcept -> async::task<expected<size_t, error>> {
        if (!_f) {
            return _none("write");
        }
        return _f.async_write(data);
    }

    auto serial_port::close() const noexcept -> expected<void, error> {
        if (!_f) {
            return {};
        }
        return _f.close();
    }

    auto serial_port::async_drain() noexcept -> async::task<expected<void, error>> {
        serial_port self = *this;
        co_return co_await async::spawn_blocking([self]() mutable { return self.drain(); });
    }
}

namespace sgcl::inline v1::io {
    auto serial_port::_none(const char* op) noexcept -> async::task<expected<size_t, error>> {
        co_return detail::fail(error(errc::closed, op));
    }
}

namespace sgcl::inline v1::io::detail {
    constinit ClosedPort closed_port;

    // A port of nothing's own answers, each made by one (DESIGN 780)
    auto ClosedPort::read(span<byte> buffer) const -> expected<size_t, error> {
        return serial_port().read(buffer);
    }

    auto ClosedPort::async_read(const slice<byte>& buffer) const noexcept -> async::task<expected<size_t, error>> {
        return serial_port().async_read(buffer);
    }

    auto ClosedPort::write(span<const byte> data) const -> expected<size_t, error> {
        return serial_port().write(data);
    }

    auto ClosedPort::async_write(const slice<const byte>& data) const noexcept -> async::task<expected<size_t, error>> {
        return serial_port().async_write(data);
    }
}
