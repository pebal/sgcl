//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/posix_serial.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/file.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/mixin/writer.h>
#include <sgcl/io/reader.h>

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <fcntl.h>
#include <unistd.h>

namespace sgcl::inline v1::io {
    // A serial port (Qt's QSerialPort, pyserial, go.bug.st/serial): a
    // device a program talks to byte by byte — a USB adapter, a board, a
    // modem, Modbus RTU — opened with its speed and its frame, read and
    // written as a stream, without a thread while it waits (the descriptor
    // is non-blocking, served by the reactor as a pipe is), its modem lines
    // read and set, a break sent.

    // The parity bit of a character: none, odd, even, or always 1 (mark)
    // or 0 (space; Linux's CMSPAR, ENOTSUP on macOS)
    enum class parity { none, odd, even, mark, space };

    // How the two ends hold each other back: not at all, by the RTS and CTS
    // lines (hardware), or by the XON and XOFF characters (software)
    enum class flow_control { none, hardware, software };

    struct serial_options {
        unsigned baud = 9600;                         // bits per second; on macOS any rate the device takes, on Linux the termios rates
        int data_bits = 8;                            // 5 to 8
        io::parity parity = io::parity::none;
        int stop_bits = 1;                            // 1 or 2
        io::flow_control flow = io::flow_control::none;
        bool exclusive = true;                        // no other open of the device while this one lasts (TIOCEXCL)
    };

    // The modem lines of a port: what the device says (CTS, DSR, CD, RI)
    // and what this end says (DTR, RTS)
    struct modem_lines {
        bool cts = false;
        bool dsr = false;
        bool cd = false;
        bool ri = false;
        bool dtr = false;
        bool rts = false;

        friend bool operator==(const modem_lines&, const modem_lines&) noexcept = default;
    };

    namespace detail {
        // The termios of the options: raw (no line discipline, no echo, no
        // signal, no translation of a byte), the frame, the flow control,
        // the speed; the device's own when it refuses the speed
        SGCL_API expected<void, error> configure_serial(int fd, const serial_options& o, const string& path) noexcept;
    }

    class serial_port final
    : public mixin::reader<serial_port>
    , public mixin::writer<serial_port> {
    public:
        using families = sgcl::families<family::closer, family::reader, family::writer>;

        using mixin::writer<serial_port>::write;
        using mixin::writer<serial_port>::async_write;

        // A port of nothing: every operation fails as a closed file's
        serial_port() noexcept = default;

        // The bytes come as the device sends them: a read gives what is
        // there (at least one byte), waiting for the first. The primitives
        // are const, as every handle's are: they move the file's state that
        // the copies share, not the port object (DESIGN 763 point 7, 774)
        SGCL_API expected<size_t, error> read(span<byte> buffer) const;

        SGCL_API async::task<expected<size_t, error>> async_read(const slice<byte>& buffer) const noexcept;

        SGCL_API expected<size_t, error> write(span<const byte> data) const;

        SGCL_API async::task<expected<size_t, error>> async_write(const slice<const byte>& data) const noexcept;

        SGCL_API expected<void, error> close() const noexcept;

        SGCL_INLINE_HOT bool is_closed() const noexcept {
            return _closed();
        }

        SGCL_INLINE_HOT int fd() const noexcept {
            return _f ? _f.fd() : -1;
        }

        // The file under the port, for what takes one (a child's stream)
        SGCL_INLINE_HOT const io::file& file() const noexcept {
            return _f;
        }

        // The speed, the frame and the flow control changed
        SGCL_API expected<void, error> configure(const serial_options& o) noexcept;

        // The DTR and RTS lines set or cleared
        expected<void, error> set_dtr(bool on) noexcept {
            return _line(detail::tty::LineDtr, on, "set_dtr");
        }

        expected<void, error> set_rts(bool on) noexcept {
            return _line(detail::tty::LineRts, on, "set_rts");
        }

        // The modem lines now
        SGCL_API expected<modem_lines, error> modem_status() const noexcept;

        // A break: the line held at 0 for the time (250 ms by default), as
        // a device that wants one to reset takes it; waits that long
        SGCL_API expected<void, error> send_break(duration d = std::chrono::milliseconds(250)) noexcept;

        // Every byte written sent by the device (tcdrain); `co_await
        // async_drain()` in a task, on the blocking pool
        SGCL_API expected<void, error> drain() noexcept;

        SGCL_API async::task<expected<void, error>> async_drain() noexcept;

        // What the device sent and nobody read, dropped (tcflush of input)
        SGCL_API expected<void, error> discard_input() noexcept;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_f);
        }

    private:
        friend expected<serial_port, error> open_serial(const string& path, const serial_options& o) noexcept;

        friend struct detail::StreamDescriptor;

        // The port as a stream handle (io::stream s = port;, io::reader in =
        // port;): the state of the file under it is bound, the object the
        // copies of the port share, never the port object, and the file's
        // tables (reader_table<FileState>, writer_table<FileState>) serve
        // the value, as the port's read, write and close are the file's. A
        // port of nothing (an empty file) makes an empty value
        friend struct detail::HandleAccess;

        SGCL_INLINE_HOT const tracked_ptr<detail::FileState>& _stream_state() const noexcept {
            return detail::FileAccess::state(_f);
        }

        SGCL_INLINE_HOT explicit serial_port(const io::file& f) noexcept
        : _f(f) {
        }

        // The port's descriptor for a child process (io::command, through
        // detail::StreamDescriptor): FileState::dup_for_child, made while it
        // is held, put in blocking mode (the port is opened non-blocking),
        // the port served by the blocking pool from then on
        SGCL_INLINE_HOT int dup_for_child() const noexcept {
            return detail::FileAccess::dup_for_child(_f);
        }

        // the async forms of a port of nothing: closed at once
        SGCL_API static async::task<expected<size_t, error>> _none(const char* op) noexcept;

        SGCL_INLINE_HOT bool _closed() const noexcept {
            return !_f || _f.is_closed();
        }

        // f(descriptor) with the port's descriptor held (FileState::with_fd):
        // a copy of the port closed on another thread meanwhile cannot give
        // its number to another file under the call (audit io-rest 5).
        // False, f not called, for a port of nothing or closed
        template<class F>
        SGCL_INLINE_HOT bool _held(F&& f) const noexcept {
            return detail::FileAccess::with_fd(_f, std::forward<F>(f));
        }

        SGCL_INLINE_HOT string _path() const noexcept {
            return _f ? _f.path() : string();
        }

        SGCL_API expected<void, error> _line(int bit, bool on, const char* op) noexcept;

        io::file _f;
    };

    // its dup for a child reached by detail::StreamDescriptor (stream.h), never fd()
    static_assert(detail::StreamDescriptor::has_dup_for_child<serial_port>);

    namespace detail {
        template<>
        inline constexpr bool IsStreamHandle<serial_port> = true;

        // What the providers' forms (read_full, read_all, copy_to,
        // async_write of a text, …) of a port of nothing bind (DESIGN 780):
        // a stream the library keeps for the life of the process, an empty
        // object (no tracked word, nothing it reaches), whose read and write
        // are those of a port of nothing, errc::closed, and whose close
        // closes nothing; so every operation of a port of nothing fails as
        // the port's page says, never through an empty value
        class ClosedPort final {
        public:
            using families = sgcl::families<family::closer, family::reader, family::writer>;

            SGCL_API expected<size_t, error> read(span<byte> buffer) const;

            SGCL_API async::task<expected<size_t, error>> async_read(const slice<byte>& buffer) const noexcept;

            SGCL_API expected<size_t, error> write(span<const byte> data) const;

            SGCL_API async::task<expected<size_t, error>> async_write(const slice<const byte>& data) const noexcept;

            SGCL_INLINE_HOT expected<void, error> close() const noexcept {
                return {};
            }
        };

        SGCL_API extern constinit ClosedPort closed_port;

        template<>
        inline constexpr bool ProcessLifetime<ClosedPort> = true;

        template<>
        struct EmptyHandle<serial_port> {
            static constexpr const char* name = nullptr;

            SGCL_INLINE_HOT static ClosedPort& stream() noexcept {
                return closed_port;
            }
        };
    }

    // A serial port opened and configured: the device (/dev/cu.usbserial-1410
    // on macOS, /dev/ttyUSB0 on Linux) with O_NOCTTY (it never becomes the
    // controlling terminal), non-blocking, exclusive unless asked otherwise,
    // in raw mode at the options' speed and frame. ENOENT, EBUSY (another
    // program holds it exclusively), EACCES (Linux: the dialout group),
    // EINVAL for options outside their range or a rate Linux has no
    // constant of, ENOTSUP for mark or space parity on macOS
    [[nodiscard]] SGCL_API expected<serial_port, error> open_serial(const string& path, const serial_options& o = {}) noexcept;

    // The serial ports of the system, sorted: on macOS the callout devices
    // (/dev/cu.*, what a program opens; the /dev/tty.* of a pair waits for
    // the carrier), on Linux every /dev entry of /sys/class/tty with a
    // device behind it (ttyS*, ttyUSB*, ttyACM*, ttyAMA*); none is opened
    SGCL_API expected<vector<string>, error> serial_ports() noexcept;
}
