//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The drop harness's makers of the streams and keys (tests/drop/row.h):
// compressors and archives over files of the row's directory, encoders over
// a file, io's adapters, the keys and key sets whose close() zeroes them,
// settings watching their file, office's writers, slog's targets; and the
// rest of async (pacers armed, a generator suspended, a supervisor's and a
// task group's children waiting).
#include <tests/drop/makers.h>

#include <sgcl/async/coroutine.h>
#include <sgcl/async/debounce.h>
#include <sgcl/async/event.h>
#include <sgcl/async/generator.h>
#include <sgcl/async/supervisor.h>
#include <sgcl/async/task_group.h>
#include <sgcl/compress/brotli.h>
#include <sgcl/compress/bzip2.h>
#include <sgcl/compress/flate.h>
#include <sgcl/compress/gzip.h>
#include <sgcl/compress/lz4.h>
#include <sgcl/compress/lzma.h>
#include <sgcl/compress/lzw.h>
#include <sgcl/compress/sevenzip.h>
#include <sgcl/compress/snappy.h>
#include <sgcl/compress/tar.h>
#include <sgcl/compress/xz.h>
#include <sgcl/compress/zip.h>
#include <sgcl/compress/zlib.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/crypto/age.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/hpke.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/crypto/mldsa.h>
#include <sgcl/crypto/openpgp.h>
#include <sgcl/crypto/pkcs11.h>
#include <sgcl/crypto/pkcs12.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/sealer.h>
#include <sgcl/crypto/slhdsa.h>
#include <sgcl/crypto/x25519.h>
#include <sgcl/crypto/x448.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/encoding/ascii85.h>
#include <sgcl/encoding/base32.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/hex.h>
#include <sgcl/encoding/quoted_printable.h>
#include <sgcl/encoding/settings.h>
#include <sgcl/io/exec.h>
#include <sgcl/io/file.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/lock.h>
#include <sgcl/io/os.h>
#include <sgcl/io/stream.h>
#include <sgcl/office/arrow.h>
#include <sgcl/office/avro_file.h>
#include <sgcl/office/sheets.h>
#include <sgcl/slog/audit.h>
#include <sgcl/slog/rotating_file.h>
#include <sgcl/slog/syslog.h>
#if defined(SGCL_TEST_PKCS11_TOKEN)
#include <tests/common/pkcs11_token.h>
#endif

#include <string>

#include <signal.h>
#include <sys/wait.h>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

using namespace sgcl;

namespace {
    using back_ptr = tracked_ptr<void>;

    const std::string text(4096, 't');

    io::file new_file(drop::ctx& c, const std::string& name) {
        auto f = io::open(string(c.fix().dir + "/" + name), io::open_flags::write | io::open_flags::create | io::open_flags::truncate);
        EXPECT_TRUE(f) << name;
        return f ? *f : io::file();
    }

    io::file file_of(drop::ctx& c, const std::string& name, span<const byte> data) {
        const std::string path = c.fix().dir + "/" + name;
        EXPECT_TRUE(io::write_file(string(path), data));
        auto f = io::open(string(path));
        EXPECT_TRUE(f) << name;
        return f ? *f : io::file();
    }

    span<const byte> bytes_of(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    struct row_record {
        string name;
        int64_t id = 0;
        void describe(field_list& f) {
            f.add("name", name);
            f.add("id", id);
        }
    };

    struct app_settings {
        int port = 8080;
        void describe(field_list& f) {
            f.add("port", port);
        }
    };

    async::generator<int> numbers(back_ptr keep) {
        for (int i = 0;; ++i) {
            co_yield i;
        }
        (void)keep;
    }

    // One value taken from a generator the case's node holds
    async::task<> step_once(async::generator<int>* g) {
        (void)co_await g->next();
    }

    async::task<> wait_never(async::event e, back_ptr keep) {
        co_await e;
        (void)keep;
    }
}

namespace drop_makers {
    // ---- compress: a writer with bytes written and not closed, over a file;
    // a reader with its first byte read, over a file of the format ----
    template<class F>
    void compress_writer(drop::ctx& c) {
        io::file f = new_file(c, "out.bin");
        auto& w = c.make<typename F::writer>(io::writer(f));
        (void)w.write(bytes_of(text));
        c.keep(f);
    }

    template<class F>
    void compress_reader(drop::ctx& c) {
        auto packed = F::compress(bytes_of(text));
        io::file f = file_of(c, "in.bin", packed.as_span());
        auto& r = c.make<typename F::reader>(io::reader(f));
        byte one[1];
        (void)r.read(span<byte>(one, 1));
        c.keep(f);
    }

#define DROP_COMPRESS(name)                                  \
    void compress_##name##_writer(drop::ctx& c) {            \
        compress_writer<compress::name>(c);                  \
    }                                                        \
    void compress_##name##_reader(drop::ctx& c) {            \
        compress_reader<compress::name>(c);                  \
    }
    DROP_COMPRESS(brotli)
    DROP_COMPRESS(bzip2)
    DROP_COMPRESS(flate)
    DROP_COMPRESS(gzip)
    DROP_COMPRESS(lz4)
    DROP_COMPRESS(lzma)
    DROP_COMPRESS(snappy)
    DROP_COMPRESS(xz)
    DROP_COMPRESS(zlib)
    DROP_COMPRESS(zstd)
#undef DROP_COMPRESS

    void compress_lzw_writer(drop::ctx& c) {
        io::file f = new_file(c, "out.lzw");
        auto& w = c.make<compress::lzw::writer>(io::writer(f), compress::lzw::order::msb, 8);
        (void)w.write(bytes_of(text));
        c.keep(f);
    }

    void compress_lzw_reader(drop::ctx& c) {
        auto packed = compress::lzw::compress(bytes_of(text), compress::lzw::order::msb, 8);
        io::file f = file_of(c, "in.lzw", packed.as_span());
        auto& r = c.make<compress::lzw::reader>(io::reader(f), compress::lzw::order::msb, 8);
        byte one[1];
        (void)r.read(span<byte>(one, 1));
        c.keep(f);
    }

    void compress_tar_writer(drop::ctx& c) {
        io::file f = new_file(c, "out.tar");
        auto& w = c.make<compress::tar::writer>(io::writer(f));
        (void)w.write_header(compress::tar::entry{.name = "a.txt", .size = 4096});
        c.keep(f);
    }

    void compress_tar_reader(drop::ctx& c) {
        io::buffer archive;
        {
            compress::tar::writer w(archive);
            (void)w.write_header(compress::tar::entry{.name = "a.txt", .size = 4});
            (void)w.write(string("data"));
            (void)w.close();
        }
        io::file f = file_of(c, "in.tar", archive.data().as_span());
        auto& r = c.make<compress::tar::reader>(io::reader(f));
        (void)r.next();
        c.keep(f);
    }

    void compress_zip_writer(drop::ctx& c) {
        io::file f = new_file(c, "out.zip");
        auto& w = c.make<compress::zip::writer>(io::writer(f));
        auto e = w.create("a.txt");
        if (e) {
            (void)e->write(string("begun"));
        }
        c.keep(f);
    }

    void compress_zip_archive(drop::ctx& c) {
        const std::string path = c.fix().dir + "/in.zip";
        {
            auto f = io::open(string(path), io::open_flags::write | io::open_flags::create | io::open_flags::truncate).value();
            compress::zip::writer w{io::writer(f)};
            (void)w.add("a.txt", bytes_of(text));
            (void)w.close();
            (void)f.close();
        }
        auto a = compress::zip::archive::open(string(path));
        ASSERT_TRUE(a) << a.error().message();
        c.keep(std::move(*a));
    }

    void compress_sevenzip_writer(drop::ctx& c) {
        auto& w = c.make<compress::sevenzip::writer>(string(c.fix().dir + "/out.7z"));
        (void)w.add("a.txt", bytes_of(text));
    }

    void compress_sevenzip_archive(drop::ctx& c) {
        const std::string path = c.fix().dir + "/in.7z";
        {
            compress::sevenzip::writer w{string(path)};
            (void)w.add("a.txt", bytes_of(text));
            (void)w.close();
        }
        auto a = compress::sevenzip::archive::open(string(path));
        ASSERT_TRUE(a) << a.error().message();
        c.keep(std::move(*a));
    }

    // ---- crypto ----
    template<class K>
    void key(drop::ctx& c) {
        c.keep(K::generate());
    }

#define DROP_KEY(ns)                                         \
    void crypto_##ns##_private_key(drop::ctx& c) {           \
        key<crypto::ns::private_key>(c);                     \
    }
    DROP_KEY(ed25519)
    DROP_KEY(ed448)
    DROP_KEY(x25519)
    DROP_KEY(x448)
    DROP_KEY(mldsa44)
    DROP_KEY(mldsa65)
    DROP_KEY(mldsa87)
    DROP_KEY(slhdsa_sha2_128f)
    DROP_KEY(slhdsa_sha2_128s)
    DROP_KEY(slhdsa_sha2_192f)
    DROP_KEY(slhdsa_sha2_192s)
    DROP_KEY(slhdsa_sha2_256f)
    DROP_KEY(slhdsa_sha2_256s)
    DROP_KEY(slhdsa_shake_128f)
    DROP_KEY(slhdsa_shake_128s)
    DROP_KEY(slhdsa_shake_192f)
    DROP_KEY(slhdsa_shake_192s)
    DROP_KEY(slhdsa_shake_256f)
    DROP_KEY(slhdsa_shake_256s)
#undef DROP_KEY

    void crypto_hpke_private_key(drop::ctx& c) {
        c.keep(crypto::hpke::private_key::generate(crypto::hpke::kem::dhkem_x25519));
    }

    void crypto_jose_jwk(drop::ctx& c) {
        c.keep(crypto::jose::jwk(crypto::x25519::private_key::generate(), {.kid = "drop"}));
    }

    void crypto_jose_jwk_set(drop::ctx& c) {
        c.keep(crypto::jose::jwk_set({crypto::jose::jwk(crypto::ed25519::private_key::generate(), {.kid = "drop"})}));
    }

    void crypto_openpgp_secret_key(drop::ctx& c) {
        c.keep(crypto::openpgp::secret_key::generate({.user_ids = {"Drop <drop@example.org>"}}));
    }

    void crypto_pkcs12(drop::ctx& c) {
        auto key = crypto::p256::private_key::generate();
        crypto::x509::certificate_template t;
        t.common_name = "drop.test";
        crypto::x509::chain chain;
        chain.push_back(crypto::x509::create_certificate(t, key).value());
        auto file = crypto::pkcs12::encode(key, chain, crypto::secret_text("password").as_span(), {});
        auto read = crypto::pkcs12::parse(file, crypto::secret_text("password").as_span());
        ASSERT_TRUE(read) << read.error().message();
        c.keep(std::move(*read));
    }

    void crypto_sealer(drop::ctx& c) {
        c.keep(crypto::sealer::generate());
    }

    // An age writer with bytes written to a file, not closed
    void crypto_age_writer(drop::ctx& c) {
        auto id = crypto::age::identity::generate();
        io::file f = new_file(c, "out.age");
        auto& w = c.make<crypto::age::writer>(io::writer(f), id.to_recipient());
        (void)w.write(bytes_of(text));
        c.keep(f);
    }

    void crypto_age_reader(drop::ctx& c) {
        auto id = crypto::age::identity::generate();
        io::buffer sealed;
        {
            crypto::age::writer w(io::writer(sealed), id.to_recipient());
            (void)w.write(bytes_of(text));
            (void)w.close();
        }
        io::file f = file_of(c, "in.age", sealed.data().as_span());
        auto& r = c.make<crypto::age::reader>(io::reader(f), id);
        byte one[1];
        (void)r.read(span<byte>(one, 1));
        c.keep(f);
    }

#if defined(SGCL_TEST_PKCS11_TOKEN)
    void crypto_pkcs11_module(drop::ctx& c) {
        pkcs11_test::control(0);
        auto m = crypto::pkcs11::module::load(string(SGCL_TEST_PKCS11_TOKEN));
        ASSERT_TRUE(m) << m.error().message();
        c.keep(*m);
    }

    void crypto_pkcs11_session(drop::ctx& c) {
        c.keep(pkcs11_test::session());
    }
#endif

    // ---- encoding ----
    template<class E>
    void encoder_over_file(drop::ctx& c, E e) {
        (void)e.write(bytes_of(text));
        c.keep(std::move(e));
    }

    void encoding_ascii85_encoder(drop::ctx& c) {
        io::file f = new_file(c, "a85");
        c.keep(f);
        encoder_over_file(c, encoding::ascii85::encoder_to(io::writer(f)));
    }

    void encoding_ascii85_decoder(drop::ctx& c) {
        io::file f = file_of(c, "a85", bytes_of(std::string("87cURD]i,\"Ebo80")));
        c.keep(f);
        c.keep(encoding::ascii85::decoder_from(io::reader(f)));
    }

    void encoding_base32_encoder(drop::ctx& c) {
        io::file f = new_file(c, "b32");
        c.keep(f);
        encoder_over_file(c, encoding::base32::standard.encoder_to(io::writer(f)));
    }

    void encoding_base32_decoder(drop::ctx& c) {
        io::file f = file_of(c, "b32", bytes_of(std::string("MZXW6YTBOI======")));
        c.keep(f);
        c.keep(encoding::base32::standard.decoder_from(io::reader(f)));
    }

    void encoding_base64_encoder(drop::ctx& c) {
        io::file f = new_file(c, "b64");
        c.keep(f);
        encoder_over_file(c, encoding::base64::standard.encoder_to(io::writer(f)));
    }

    void encoding_base64_decoder(drop::ctx& c) {
        io::file f = file_of(c, "b64", bytes_of(std::string("Zm9vYmFy")));
        c.keep(f);
        c.keep(encoding::base64::standard.decoder_from(io::reader(f)));
    }

    void encoding_hex_encoder(drop::ctx& c) {
        io::file f = new_file(c, "hex");
        c.keep(f);
        encoder_over_file(c, encoding::hex::encoder_to(io::writer(f)));
    }

    void encoding_hex_decoder(drop::ctx& c) {
        io::file f = file_of(c, "hex", bytes_of(std::string("666f6f")));
        c.keep(f);
        c.keep(encoding::hex::decoder_from(io::reader(f)));
    }

    void encoding_hex_dumper(drop::ctx& c) {
        io::file f = new_file(c, "dump");
        c.keep(f);
        encoder_over_file(c, encoding::hex::dumper_to(io::writer(f)));
    }

    void encoding_quoted_printable_encoder(drop::ctx& c) {
        io::file f = new_file(c, "qp");
        c.keep(f);
        encoder_over_file(c, encoding::quoted_printable::standard.encoder_to(io::writer(f)));
    }

    void encoding_quoted_printable_decoder(drop::ctx& c) {
        io::file f = file_of(c, "qp", bytes_of(std::string("caf=C3=A9")));
        c.keep(f);
        c.keep(encoding::quoted_printable::standard.decoder_from(io::reader(f)));
    }

    // Settings read from a file of the row's directory and watching it
    void encoding_settings(drop::ctx& c) {
        const std::string path = c.fix().dir + "/app.toml";
        ASSERT_TRUE(io::write_file(string(path), string("port = 9000\n")));
        encoding::settings<app_settings>::options o;
        o.file = string(path);
        o.watch = true;
        if (auto b = c.back()) {
            o.on_error = [b](const encoding::error&) { (void)b; };
        }
        auto s = encoding::settings<app_settings>::load(o);
        ASSERT_TRUE(s) << s.error().message();
        c.keep(*s);
    }

    // ---- io's adapters and locks ----
    void io_buffer(drop::ctx& c) {
        io::buffer b;
        (void)b.write(string("held"));
        c.keep(b);
    }

    void io_discard_writer(drop::ctx& c) {
        c.keep(io::discard_writer());
    }

    void io_standard_stream(drop::ctx& c) {
        c.make<io::standard_stream>(2, "stderr");
    }

    void io_limit_reader(drop::ctx& c) {
        io::file f = file_of(c, "l", bytes_of(text));
        c.keep(f);
        c.keep(io::limit_reader(io::reader(f), 16));
    }

    void io_tee_reader(drop::ctx& c) {
        io::file in = file_of(c, "t", bytes_of(text));
        io::file out = new_file(c, "t.copy");
        c.keep(in);
        c.keep(out);
        c.keep(io::tee_reader(io::reader(in), io::writer(out)));
    }

    void io_multi_reader(drop::ctx& c) {
        io::file a = file_of(c, "a", bytes_of(text));
        io::file b = file_of(c, "b", bytes_of(text));
        c.keep(a);
        c.keep(b);
        c.keep(io::multi_reader(vector<io::reader>{io::reader(a), io::reader(b)}));
    }

    void io_multi_writer(drop::ctx& c) {
        io::file a = new_file(c, "wa");
        io::file b = new_file(c, "wb");
        c.keep(a);
        c.keep(b);
        c.keep(io::multi_writer(vector<io::writer>{io::writer(a), io::writer(b)}));
    }

    void io_transform_reader(drop::ctx& c) {
        io::file f = file_of(c, "x", bytes_of(text));
        c.keep(f);
        c.keep(io::transform_reader(io::reader(f), [](span<byte> b) { return b.size(); }));
    }

    void io_file_lock(drop::ctx& c) {
        const std::string path = c.fix().dir + "/lock";
        auto l = io::lock_file(string(path));
        ASSERT_TRUE(l) << l.error().message();
        c.keep(std::move(*l));
    }

    // A child that sleeps, never waited for. A dropped process waits for
    // nothing and stays a zombie until reaped (its page, as Go's): the
    // teardown, holding only its id (a handle would keep its state),
    // ends and reaps it
    void io_process(drop::ctx& c) {
        io::command cmd("/bin/sleep", "300");
        auto started = cmd.start();
        ASSERT_TRUE(started) << started.error().message();
        const int pid = cmd.process.pid();
        c.fix().teardown.push_back([pid] {
            ::kill(pid, SIGKILL);
            int status = 0;
            (void)::waitpid(pid, &status, 0);
        });
        c.keep(cmd.process);
    }

    // ---- office's writers over files of the row's directory ----
    void office_arrow_writer(drop::ctx& c) {
        vector<row_record> rows = {{"a", 1}, {"b", 2}};
        auto batch = office::record_batch::of(rows).value();
        auto w = office::arrow_writer::create(string(c.fix().dir + "/x.feather"), batch.schema());
        ASSERT_TRUE(w) << w.error().message();
        (void)w->write(batch);
        c.keep(std::move(*w));
    }

    void office_avro_file_writer(drop::ctx& c) {
        auto w = office::avro_file_writer::create(string(c.fix().dir + "/x.avro"), encoding::avro_schema::of<row_record>());
        ASSERT_TRUE(w) << w.error().message();
        (void)w->write(row_record{"a", 1});
        c.keep(std::move(*w));
    }

    void office_workbook_writer(drop::ctx& c) {
        auto w = office::workbook_writer::create(string(c.fix().dir + "/x.xlsx"));
        ASSERT_TRUE(w) << w.error().message();
        (void)w->add_sheet("one");
        (void)w->write_row({"a", 1});
        c.keep(std::move(*w));
    }

    // ---- slog ----
    void slog_rotating_file(drop::ctx& c) {
        auto out = slog::rotating_file::open(string(c.fix().dir + "/app.log"), {.max_size = 4096, .keep = 2});
        ASSERT_TRUE(out) << out.error().message();
        (void)out->write(string("a record\n"));
        c.keep(*out);
    }

    void slog_audit_file(drop::ctx& c) {
        auto a = slog::audit_file::open(string(c.fix().dir + "/audit.log"), crypto::ed25519::private_key::generate());
        ASSERT_TRUE(a) << a.error().message();
        (void)a->write(string("{\"msg\":\"a\"}\n"));
        c.keep(*a);
    }

    void slog_syslog(drop::ctx& c) {
        io::file f = new_file(c, "syslog.out");
        c.keep(f);
        c.keep(slog::syslog(io::writer(f), {.app_name = "drop"}));
    }

    // journald on a datagram socket of the row's directory, standing in for
    // the daemon's (slog::detail::SyslogAccess, the tests' way: the
    // journal's own socket is Linux's)
    void slog_journald_setup(drop::fixture& f) {
        const std::string path = f.dir + "/journal.sock";
        const int fd = ::socket(AF_UNIX, SOCK_DGRAM, 0);
        ASSERT_GE(fd, 0);
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        std::snprintf(a.sun_path, sizeof(a.sun_path), "%s", path.c_str());
        ASSERT_EQ(::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof(a)), 0);
        f.address = path;
        f.teardown.push_back([fd] { ::close(fd); });
    }

    void slog_journald(drop::ctx& c) {
        auto j = slog::detail::SyslogAccess::journal_at(c.fix().address.c_str(), string("drop"));
        ASSERT_TRUE(j) << j.error().message();
        c.keep(*j);
    }

    // ---- async: pacers, a generator, a supervisor, a task group ----
    // A pacer's pending call runs at its time whoever holds the pacer (a
    // task nobody waits for, RULES 3.10): the row checks that nothing is
    // left once it ran, so the wait is short
    void async_debounce(drop::ctx& c) {
        async::debounce d(std::chrono::milliseconds(100), [b = c.back()] { (void)b; });
        d();   // a call pending: its timer task asleep
        c.keep(d);
    }

    void async_throttle(drop::ctx& c) {
        async::throttle t(std::chrono::milliseconds(100), [b = c.back()] { (void)b; });
        t();
        t();   // the trailing call pending to the end of the period
        c.keep(t);
    }

    void async_generator(drop::ctx& c) {
        auto& g = c.make<async::generator<int>>(numbers(c.back()));
        step_once(&g).wait();   // suspended after its first value
    }

    // A supervisor running one child that waits for ever
    void async_supervisor(drop::ctx& c) {
        async::supervisor s;
        s.add("waiter", [b = c.back()]() -> async::task<> {
            async::event never;
            co_await never;
            (void)b;
        });
        auto run = async::spawn(s.run());
        c.keep(s);
        c.keep(std::move(run));
    }

    // A task group with a child waiting on an event only it holds
    void async_task_group(drop::ctx& c) {
        auto& g = c.make<async::task_group>();
        async::event never;
        g.go(wait_never(never, c.back()));
    }
}
