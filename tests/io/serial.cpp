//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::serial_port with no hardware: a pseudo-terminal's terminal end is a
// tty as a serial device is, so the termios it is configured with is read
// back from it, and the bytes go to and from the pty's master. The
// declarations of io/detail/posix_serial.h against <termios.h> and
// <sys/ioctl.h>, checked against the macOS 26.5 SDK (Xcode's MacOSX.sdk).
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/common/temp_dir.h>

#include <cstring>
#include <dlfcn.h>
#include <string>
#include <sys/ioctl.h>
#include <termios.h>

#include <sgcl/io/detail/posix_serial.h>

namespace {
    namespace io = sgcl::io;
    namespace async = sgcl::async;
    namespace tty = sgcl::io::detail::tty;
    using sgcl::string;
}

static_assert(tty::IgnoreParity == IGNPAR);
static_assert(tty::CheckParity == INPCK);
static_assert(tty::InputFlowControl == IXOFF);
static_assert(tty::AnyRestarts == IXANY);
static_assert(tty::CharacterSize5 == CS5);
static_assert(tty::CharacterSize6 == CS6);
static_assert(tty::CharacterSize7 == CS7);
static_assert(tty::TwoStopBits == CSTOPB);
static_assert(tty::Receiver == CREAD);
static_assert(tty::OddParity == PARODD);
static_assert(tty::HangUpOnClose == HUPCL);
static_assert(tty::Local == CLOCAL);
static_assert(tty::HardwareFlow == CRTSCTS);
static_assert(tty::FlushInput == TCIFLUSH);
static_assert(tty::FlushOutput == TCOFLUSH);
static_assert(tty::LineDtr == TIOCM_DTR);
static_assert(tty::LineRts == TIOCM_RTS);
static_assert(tty::LineCts == TIOCM_CTS);
static_assert(tty::LineCd == TIOCM_CD);
static_assert(tty::LineRi == TIOCM_RI);
static_assert(tty::LineDsr == TIOCM_DSR);
static_assert(tty::GetModemLines == TIOCMGET);
static_assert(tty::SetModemLines == TIOCMBIS);
static_assert(tty::ClearModemLines == TIOCMBIC);
static_assert(tty::SetBreak == TIOCSBRK);
static_assert(tty::ClearBreak == TIOCCBRK);
static_assert(tty::Exclusive == TIOCEXCL);
#if defined(__APPLE__)
static_assert(tty::SetSpeed == 0x80085402);   // _IOW('T', 2, speed_t), IOKit/serial/ioss.h
#endif

TEST(IoSerialPlatform_Tests, TheSameSymbols) {
    EXPECT_EQ(reinterpret_cast<void*>(&tty::sgcl_tcdrain), ::dlsym(RTLD_DEFAULT, "tcdrain"));
    EXPECT_EQ(reinterpret_cast<void*>(&tty::sgcl_tcflush), ::dlsym(RTLD_DEFAULT, "tcflush"));
    EXPECT_EQ(reinterpret_cast<void*>(&tty::sgcl_cfsetispeed), ::dlsym(RTLD_DEFAULT, "cfsetispeed"));
    EXPECT_EQ(reinterpret_cast<void*>(&tty::sgcl_cfsetospeed), ::dlsym(RTLD_DEFAULT, "cfsetospeed"));
}

namespace {
    struct termios attributes_of(const string& path) {
        int fd = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
        struct termios t = {};
        EXPECT_GE(fd, 0);
        EXPECT_EQ(::tcgetattr(fd, &t), 0);
        ::close(fd);
        return t;
    }
}

TEST(IoSerial_Tests, ConfiguredAsAsked) {
    io::pty p = io::open_pty().value();
    io::serial_options o;
    o.baud = 115200;
    o.data_bits = 7;
    o.parity = io::parity::even;
    o.stop_bits = 2;
    o.flow = io::flow_control::hardware;
    o.exclusive = false;   // the check below opens the device again
    auto port = io::open_serial(p.name(), o);
    ASSERT_TRUE(port) << port.error().message();
    struct termios t = attributes_of(p.name());
    EXPECT_EQ(t.c_cflag & CSIZE, tcflag_t(CS7));
    EXPECT_TRUE(t.c_cflag & PARENB);
    EXPECT_FALSE(t.c_cflag & PARODD);
    EXPECT_TRUE(t.c_cflag & CSTOPB);
    EXPECT_EQ(t.c_cflag & CRTSCTS, tcflag_t(CRTSCTS));
    EXPECT_TRUE(t.c_cflag & CLOCAL);
    EXPECT_TRUE(t.c_cflag & CREAD);
    EXPECT_TRUE(t.c_iflag & INPCK);
    EXPECT_FALSE(t.c_lflag & (ICANON | ECHO | ISIG));
    EXPECT_FALSE(t.c_oflag & OPOST);
    EXPECT_EQ(::cfgetospeed(&t), speed_t(B115200));
    // again: 8N1, software flow
    ASSERT_TRUE(port->configure({.baud = 9600, .flow = io::flow_control::software}));
    t = attributes_of(p.name());
    EXPECT_EQ(t.c_cflag & CSIZE, tcflag_t(CS8));
    EXPECT_FALSE(t.c_cflag & (PARENB | CSTOPB | CRTSCTS));
    EXPECT_TRUE(t.c_iflag & IXON);
    EXPECT_TRUE(t.c_iflag & IXOFF);
    EXPECT_EQ(::cfgetispeed(&t), speed_t(B9600));
    ASSERT_TRUE(port->configure({.parity = io::parity::odd}));
    t = attributes_of(p.name());
    EXPECT_TRUE((t.c_cflag & PARENB) && (t.c_cflag & PARODD));
}

TEST(IoSerial_Tests, BytesBothWays) {
    io::pty p = io::open_pty().value();
    io::serial_port port = io::open_serial(p.name(), {.baud = 57600}).value();
    ASSERT_TRUE(port.write("AT\r\n"));
    sgcl::byte b[64];
    auto n = p.read(sgcl::span<sgcl::byte>(b, sizeof b));
    ASSERT_TRUE(n);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(b), *n), "AT\r\n");   // raw: no \n made \r\n, nothing echoed
    ASSERT_TRUE(p.write(string("OK\r\n")));
    std::string got;
    while (got.size() < 4) {
        auto r = port.read(sgcl::span<sgcl::byte>(b, sizeof b));
        ASSERT_TRUE(r);
        got.append(reinterpret_cast<const char*>(b), *r);
    }
    EXPECT_EQ(got, "OK\r\n");
    // binary bytes as they are: no ^C a signal, no ^D an end, no CR a NL
    std::string binary;
    for (int i = 0; i < 256; ++i) {
        binary += char(i);
    }
    ASSERT_TRUE(p.write(string(binary)));
    got.clear();
    while (got.size() < 256) {
        auto r = port.read(sgcl::span<sgcl::byte>(b, sizeof b));
        ASSERT_TRUE(r);
        got.append(reinterpret_cast<const char*>(b), *r);
    }
    EXPECT_EQ(got, binary);
}

TEST(IoSerial_Tests, ATaskWaitsOnTheReactor) {
    io::pty p = io::open_pty().value();
    io::serial_port port = io::open_serial(p.name()).value();
    auto t = [](io::serial_port port) -> async::task<std::string> {
        sgcl::vector<sgcl::byte> buffer(16);
        auto n = co_await port.async_read(buffer);
        co_return n ? std::string(reinterpret_cast<const char*>(buffer.data()), *n) : std::string("error");
    };
    auto reading = async::spawn(t(port));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    ASSERT_TRUE(p.write(string("ping")));
    EXPECT_EQ(reading.wait(), "ping");
    auto w = [](io::serial_port port) -> async::task<bool> { co_return bool(co_await port.async_write(string("pong"))); };
    EXPECT_TRUE(async::spawn(w(port)).wait());
    sgcl::byte b[16];
    auto n = p.read(sgcl::span<sgcl::byte>(b, sizeof b));
    ASSERT_TRUE(n);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(b), *n), "pong");
}

TEST(IoSerial_Tests, Exclusive) {
    // TIOCEXCL is taken (a device's second open is EBUSY then); a pty's
    // driver on macOS does not refuse the second open, so the refusal
    // itself needs a device and is not checked here
    io::pty p = io::open_pty().value();
    auto first = io::open_serial(p.name());
    ASSERT_TRUE(first) << first.error().message();
    auto shared = io::open_serial(p.name(), {.exclusive = false});
    EXPECT_TRUE(shared || shared.error().code() == std::errc::device_or_resource_busy);
    ASSERT_TRUE(first->close());
    EXPECT_TRUE(io::open_serial(p.name()));
}

TEST(IoSerial_Tests, OptionsOutOfRange) {
    io::pty p = io::open_pty().value();
    for (io::serial_options o : {io::serial_options{.data_bits = 4}, io::serial_options{.data_bits = 9},
                                 io::serial_options{.stop_bits = 3}, io::serial_options{.stop_bits = 0}, io::serial_options{.baud = 0}}) {
        auto r = io::open_serial(p.name(), o);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), std::errc::invalid_argument);
        EXPECT_EQ(r.error().op(), "configure");
    }
#if defined(__APPLE__)
    auto mark = io::open_serial(p.name(), {.parity = io::parity::mark});
    ASSERT_FALSE(mark);
    EXPECT_EQ(mark.error().code(), std::errc::not_supported);
#endif
    auto missing = io::open_serial("/dev/sgcl-no-such-port");
    ASSERT_FALSE(missing);
    EXPECT_TRUE(missing.error().is_not_found());
    EXPECT_EQ(missing.error().op(), "open");
    // a file that is no tty
    auto dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-serial-*").value();
    ASSERT_TRUE(io::write_file(io::path::join(dir, "f"), "x"));
    auto plain = io::open_serial(io::path::join(dir, "f"), {.exclusive = false});
    ASSERT_FALSE(plain);
    EXPECT_EQ(plain.error().code(), std::errc::inappropriate_io_control_operation);
    io::remove_all(dir);
}

TEST(IoSerial_Tests, ClosedAndEmpty) {
    io::serial_port none;
    EXPECT_FALSE(none);
    EXPECT_FALSE(none.configure({}));
    EXPECT_FALSE(none.set_dtr(true));
    EXPECT_FALSE(none.modem_status());
    EXPECT_FALSE(none.send_break());
    EXPECT_FALSE(none.drain());
    EXPECT_FALSE(none.write("x"));
    sgcl::byte b[4];
    EXPECT_TRUE(none.read(sgcl::span<sgcl::byte>(b, 4)).error().is_closed());
    EXPECT_TRUE(none.close());
    EXPECT_TRUE(none.is_closed());
    EXPECT_EQ(none.fd(), -1);
    io::pty p = io::open_pty().value();
    io::serial_port port = io::open_serial(p.name()).value();
    ASSERT_TRUE(port.close());
    EXPECT_TRUE(port.is_closed());
    EXPECT_TRUE(port.configure({}).error().is_closed());
    EXPECT_TRUE(port.set_rts(false).error().is_closed());
    EXPECT_TRUE(port.modem_status().error().is_closed());
    EXPECT_TRUE(port.send_break().error().is_closed());
    EXPECT_TRUE(port.drain().error().is_closed());
    EXPECT_TRUE(port.discard_input().error().is_closed());
}

TEST(IoSerial_Tests, DrainDiscardBreakLines) {
    io::pty p = io::open_pty().value();
    io::serial_port port = io::open_serial(p.name()).value();
    ASSERT_TRUE(port.write("x"));
    sgcl::byte b[8];
    ASSERT_TRUE(p.read(sgcl::span<sgcl::byte>(b, sizeof b)));   // sent: a pty's output waits for its master's read
    EXPECT_TRUE(port.drain());
    EXPECT_TRUE(async::spawn(port.async_drain()).wait());
    ASSERT_TRUE(p.write(string("unread")));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_TRUE(port.discard_input());
    // a pty has no modem lines nor a line to break: the system's answer either way, never a crash
    auto lines = port.modem_status();
    if (lines) {
        EXPECT_EQ(*lines, *lines);
    }
    (void)port.set_dtr(true);
    (void)port.set_rts(true);
    (void)port.send_break(std::chrono::milliseconds(1));
}

TEST(IoSerial_Tests, ThePortsOfTheSystem) {
    auto ports = io::serial_ports();
    ASSERT_TRUE(ports) << ports.error().message();
    for (const string& p : *ports) {
#if defined(__APPLE__)
        EXPECT_EQ(p.as_string_view().substr(0, 8), "/dev/cu.");
#endif
        EXPECT_TRUE(io::exists(p)) << p.str();
    }
    EXPECT_TRUE(std::is_sorted(ports->begin(), ports->end()));
}

#endif
