//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The expected form of every family+span pair of the public API (DESIGN
// 1078, 1079): beside the member form of a pair (a member of family::bytes,
// or of family::elements<T>, kept or read where it lies; RULES 4 "Bytes and
// elements in") a template takes `const expected<B, E>&` of a member and
// forwards its value to the member form, so that `f(io::read_file(p))`
// means exactly `f(*io::read_file(p))`: kept or read as the member is, an
// expected without a value thrown as bad_expected_access<E> with the error's
// message. At compile time, both ways (RULES 7 "Compile-time properties"),
// per pair: `whole_<pair><X>` is the form itself (called with its template
// arguments, a constructor through is_constructible), taking an expected of
// every member (a vector<byte>, a string, a string_slice, a
// slice<const byte>, a class of the test's own with an as_slice() of its
// own, an array<byte, N>, an inplace_vector<byte, N>, a class with
// as_span() alone and a vendor's type joined by family_traits with as_span()
// alone, each copied once by the member form, as its value is) and of
// nothing else (a
// std::string, a slice<byte>, a std::vector<byte>, a class with the methods
// and no families line); `plain_<pair><X>` is the call as a program writes
// it, where an expected of a type outside the family goes where it went
// before 1079 (the span form, the text form, or nowhere; these checks were
// compiled against the headers before 1079 too, where they hold). Not
// noexcept: value() throws. At run time, per pair: the error of an expected
// without a value, thrown as bad_expected_access<io::error> whose what() is
// the error's message; and the result of `f(e)` equal to that of `f(*e)`.
// What the keeping pairs keep: tests/api/expected_kept.cpp and the payload
// tests of mqtt, nats and amqp.
#include <tests/types.h>
#include <tests/source_root.h>

#include <sgcl/codec/decode.h>
#include <sgcl/codec/gif.h>
#include <sgcl/codec/png.h>
#include <sgcl/codec/webp.h>
#include <sgcl/compress/sevenzip.h>
#include <sgcl/compress/zip.h>
#include <sgcl/core/array.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/crypto/cades.h>
#include <sgcl/crypto/cms.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/pkcs12.h>
#include <sgcl/crypto/pkcs8.h>
#include <sgcl/crypto/tsp.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/encoding/compound_file.h>
#include <sgcl/io/file.h>
#include <sgcl/net/amqp/client.h>
#include <sgcl/net/amqp/types.h>
#include <sgcl/net/mqtt/client.h>
#include <sgcl/net/mqtt/types.h>
#include <sgcl/net/nats/client.h>
#include <sgcl/net/nats/types.h>
#include <sgcl/office/sheets.h>
#include <sgcl/txt/multi_search.h>
#include <sgcl/txt/regex_set.h>
#include <sgcl/txt/stencil.h>

#include <array>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

using namespace sgcl;

// A type the program cannot change, joined to family::bytes by a
// specialization of family_traits alone (MIXINS 2), with as_span() and no
// as_slice(): the member form copies it once, as its value is
namespace vendor {
    class blob {
    public:
        sgcl::span<const sgcl::byte> as_span() const noexcept {
            return sgcl::span<const sgcl::byte>(_bytes.data(), _bytes.size());
        }

    private:
        std::array<sgcl::byte, 4> _bytes{};
    };
}

template<>
struct sgcl::family_traits<vendor::blob> {
    using families = sgcl::families<sgcl::family::bytes>;
};

namespace {
    namespace mqtt = sgcl::net::mqtt;
    namespace nats = sgcl::net::nats;
    namespace amqp = sgcl::net::amqp;
    namespace zip = sgcl::compress::zip;
    namespace sevenzip = sgcl::compress::sevenzip;
    namespace cms = sgcl::crypto::cms;
    namespace cades = sgcl::crypto::cades;
    namespace tsp = sgcl::crypto::tsp;
    namespace pkcs8 = sgcl::crypto::pkcs8;
    using ed_key = sgcl::crypto::ed25519::private_key;

    template<class X>
    using result_of = expected<X, io::error>;

    // A class of the test's own declaring family::bytes, with an as_slice()
    // of its own
    class own_bytes {
    public:
        using families = sgcl::families<sgcl::family::bytes>;

        span<const byte> as_span() const noexcept {
            return _bytes.as_span();
        }

        slice<const byte> as_slice() const noexcept {
            return _bytes.as_slice();
        }

    private:
        vector<byte> _bytes;
    };

    // The minimal member: the line and as_span() over storage of its own
    class span_only {
    public:
        using families = sgcl::families<sgcl::family::bytes>;

        span<const byte> as_span() const noexcept {
            return span<const byte>(_bytes.data(), _bytes.size());
        }

    private:
        std::array<byte, 4> _bytes{};
    };

    // The methods without the line: not a member
    class undeclared_bytes {
    public:
        span<const byte> as_span() const noexcept {
            return {};
        }

        slice<const byte> as_slice() const noexcept {
            return {};
        }
    };

    // Classes of the test's own declaring family::elements<T>
    class own_strings {
    public:
        using families = sgcl::families<sgcl::family::elements<string>>;

        slice<const string> as_slice() const noexcept {
            return _items.as_slice();
        }

    private:
        vector<string> _items;
    };

    class own_values {
    public:
        using families = sgcl::families<sgcl::family::elements<txt::value>>;

        slice<const txt::value> as_slice() const noexcept {
            return _items.as_slice();
        }

    private:
        vector<txt::value> _items;
    };

    // -- the forms (whole_: the expected form itself; plain_: the call as written)
    // codec
    template<class X> concept whole_decode_frames = requires(const result_of<X>& e) { codec::decode_frames<X, io::error>(e); };
    template<class X> concept plain_decode_frames = requires(const result_of<X>& e) { codec::decode_frames(e); };
    template<class X> concept whole_gif_frames = requires(const result_of<X>& e) { codec::gif::frames<X, io::error>(e); };
    template<class X> concept plain_gif_frames = requires(const result_of<X>& e) { codec::gif::frames(e); };
    template<class X> concept whole_png_frames = requires(const result_of<X>& e) { codec::png::frames<X, io::error>(e); };
    template<class X> concept plain_png_frames = requires(const result_of<X>& e) { codec::png::frames(e); };
    template<class X> concept whole_webp_frames = requires(const result_of<X>& e) { codec::webp::frames<X, io::error>(e); };
    template<class X> concept plain_webp_frames = requires(const result_of<X>& e) { codec::webp::frames(e); };
    // net: the messages (constructors) and the clients
    template<class X> concept whole_mqtt_message = std::is_constructible_v<mqtt::message, const string&, const result_of<X>&>;
    template<class X> concept whole_mqtt_message_4 =
        std::is_constructible_v<mqtt::message, const string&, const result_of<X>&, mqtt::qos, bool>;
    template<class X> concept whole_nats_message = std::is_constructible_v<nats::message, const string&, const result_of<X>&>;
    template<class X> concept whole_mqtt_publish =
        requires(const mqtt::client& c, const result_of<X>& e) { c.publish<X, io::error>(string(), e, mqtt::qos::at_least_once, true); };
    template<class X> concept plain_mqtt_publish = requires(const mqtt::client& c, const result_of<X>& e) { c.publish(string(), e); };
    template<class X> concept whole_mqtt_async_publish =
        requires(const mqtt::client& c, const result_of<X>& e) { c.async_publish<X, io::error>(string(), e, mqtt::qos::at_least_once, true); };
    template<class X> concept plain_mqtt_async_publish = requires(const mqtt::client& c, const result_of<X>& e) { c.async_publish(string(), e); };
    template<class X> concept whole_nats_publish = requires(const nats::client& c, const result_of<X>& e) { c.publish<X, io::error>(string(), e); };
    template<class X> concept plain_nats_publish = requires(const nats::client& c, const result_of<X>& e) { c.publish(string(), e); };
    template<class X> concept whole_nats_async_publish =
        requires(const nats::client& c, const result_of<X>& e) { c.async_publish<X, io::error>(string(), e); };
    template<class X> concept plain_nats_async_publish = requires(const nats::client& c, const result_of<X>& e) { c.async_publish(string(), e); };
    template<class X> concept whole_nats_request =
        requires(const nats::client& c, const result_of<X>& e) { c.request<X, io::error>(string(), e, duration(std::chrono::seconds(1))); };
    template<class X> concept plain_nats_request = requires(const nats::client& c, const result_of<X>& e) { c.request(string(), e); };
    template<class X> concept whole_nats_async_request =
        requires(const nats::client& c, const result_of<X>& e) { c.async_request<X, io::error>(string(), e, duration(std::chrono::seconds(1))); };
    template<class X> concept plain_nats_async_request = requires(const nats::client& c, const result_of<X>& e) { c.async_request(string(), e); };
    template<class X> concept whole_nats_respond =
        requires(const nats::client& c, const nats::message& m, const result_of<X>& e) { c.respond<X, io::error>(m, e); };
    template<class X> concept plain_nats_respond = requires(const nats::client& c, const nats::message& m, const result_of<X>& e) { c.respond(m, e); };
    template<class X> concept whole_nats_async_respond =
        requires(const nats::client& c, const nats::message& m, const result_of<X>& e) { c.async_respond<X, io::error>(m, e); };
    template<class X> concept plain_nats_async_respond =
        requires(const nats::client& c, const nats::message& m, const result_of<X>& e) { c.async_respond(m, e); };
    template<class X> concept whole_amqp_publish = requires(const amqp::channel& ch, const result_of<X>& e) {
        ch.publish<X, io::error>(string(), string(), e, amqp::properties{}, amqp::publish_options{});
    };
    template<class X> concept plain_amqp_publish = requires(const amqp::channel& ch, const result_of<X>& e) { ch.publish(string(), string(), e); };
    template<class X> concept whole_amqp_async_publish = requires(const amqp::channel& ch, const result_of<X>& e) {
        ch.async_publish<X, io::error>(string(), string(), e, amqp::properties{}, amqp::publish_options{});
    };
    template<class X> concept plain_amqp_async_publish =
        requires(const amqp::channel& ch, const result_of<X>& e) { ch.async_publish(string(), string(), e); };
    template<class X> concept whole_amqp_bytes = requires(const result_of<X>& e) { amqp::field::bytes<X, io::error>(e); };
    template<class X> concept plain_amqp_bytes = requires(const result_of<X>& e) { amqp::field::bytes(e); };
    // compress: from, each arity
    template<class X> concept whole_zip_from = requires(const result_of<X>& e) { zip::archive::from<X, io::error>(e); };
    template<class X> concept plain_zip_from = requires(const result_of<X>& e) { zip::archive::from(e); };
    template<class X> concept whole_zip_from_limits =
        requires(const result_of<X>& e, const compress::limits& l) { zip::archive::from<X, io::error>(e, l); };
    template<class X> concept plain_zip_from_limits = requires(const result_of<X>& e, const compress::limits& l) { zip::archive::from(e, l); };
    template<class X> concept whole_zip_from_options =
        requires(const result_of<X>& e, const zip::options& o) { zip::archive::from<X, io::error>(e, o); };
    template<class X> concept plain_zip_from_options = requires(const result_of<X>& e, const zip::options& o) { zip::archive::from(e, o); };
    template<class X> concept whole_7z_from = requires(const result_of<X>& e) { sevenzip::archive::from<X, io::error>(e); };
    template<class X> concept plain_7z_from = requires(const result_of<X>& e) { sevenzip::archive::from(e); };
    template<class X> concept whole_7z_from_limits =
        requires(const result_of<X>& e, const compress::limits& l) { sevenzip::archive::from<X, io::error>(e, l); };
    template<class X> concept plain_7z_from_limits = requires(const result_of<X>& e, const compress::limits& l) { sevenzip::archive::from(e, l); };
    template<class X> concept whole_7z_from_options =
        requires(const result_of<X>& e, const sevenzip::options& o) { sevenzip::archive::from<X, io::error>(e, o); };
    template<class X> concept plain_7z_from_options = requires(const result_of<X>& e, const sevenzip::options& o) { sevenzip::archive::from(e, o); };
    // encoding, office
    template<class X> concept whole_compound_read = requires(const result_of<X>& e) { encoding::compound_file::read<X, io::error>(e); };
    template<class X> concept plain_compound_read = requires(const result_of<X>& e) { encoding::compound_file::read(e); };
    template<class X> concept whole_decrypt_package =
        requires(const result_of<X>& e, const crypto::secret_text& p) { office::decrypt_package<X, io::error>(e, p); };
    template<class X> concept plain_decrypt_package = requires(const result_of<X>& e, const crypto::secret_text& p) { office::decrypt_package(e, p); };
    template<class X> concept whole_encrypt_package =
        requires(const result_of<X>& e, const crypto::secret_text& p) { office::encrypt_package<X, io::error>(e, p); };
    template<class X> concept plain_encrypt_package = requires(const result_of<X>& e, const crypto::secret_text& p) { office::encrypt_package(e, p); };
    // crypto
    template<class X> concept whole_cms_verify = requires(const result_of<X>& e) { cms::verify<X, io::error>(e); };
    template<class X> concept plain_cms_verify = requires(const result_of<X>& e) { cms::verify(e); };
    template<class X> concept whole_cms_verify_o =
        requires(const result_of<X>& e, const cms::verify_options& o) { cms::verify<X, io::error>(e, o); };
    template<class X> concept plain_cms_verify_o = requires(const result_of<X>& e, const cms::verify_options& o) { cms::verify(e, o); };
    template<class X> concept whole_cms_verify_detached =
        requires(const result_of<X>& e, span<const byte> c) { cms::verify_detached<X, io::error>(e, c); };
    template<class X> concept plain_cms_verify_detached = requires(const result_of<X>& e, span<const byte> c) { cms::verify_detached(e, c); };
    template<class X> concept whole_cms_verify_detached_o =
        requires(const result_of<X>& e, span<const byte> c, const cms::verify_options& o) { cms::verify_detached<X, io::error>(e, c, o); };
    template<class X> concept plain_cms_verify_detached_o =
        requires(const result_of<X>& e, span<const byte> c, const cms::verify_options& o) { cms::verify_detached(e, c, o); };
    template<class X> concept whole_cms_decrypt = requires(const result_of<X>& e, const crypto::x509::certificate& c, const crypto::x509::signing_key& k) {
        cms::decrypt<X, io::error>(e, c, k);
    };
    template<class X> concept plain_cms_decrypt =
        requires(const result_of<X>& e, const crypto::x509::certificate& c, const crypto::x509::signing_key& k) { cms::decrypt(e, c, k); };
    template<class X> concept whole_pkcs12_parse =
        requires(const result_of<X>& e, span<const byte> p) { crypto::pkcs12::parse<X, io::error>(e, p); };
    template<class X> concept plain_pkcs12_parse = requires(const result_of<X>& e, span<const byte> p) { crypto::pkcs12::parse(e, p); };
    template<class X> concept whole_pkcs12_parse_o =
        requires(const result_of<X>& e, span<const byte> p, const crypto::pkcs12::options& o) { crypto::pkcs12::parse<X, io::error>(e, p, o); };
    template<class X> concept plain_pkcs12_parse_o =
        requires(const result_of<X>& e, span<const byte> p, const crypto::pkcs12::options& o) { crypto::pkcs12::parse(e, p, o); };
    template<class X> concept whole_pkcs8_decrypt = requires(const result_of<X>& e, span<const byte> p) { pkcs8::decrypt<X, io::error>(e, p); };
    template<class X> concept plain_pkcs8_decrypt = requires(const result_of<X>& e, span<const byte> p) { pkcs8::decrypt(e, p); };
    template<class X> concept whole_tsp_request = requires(const result_of<X>& e) { tsp::request::parse<X, io::error>(e); };
    template<class X> concept plain_tsp_request = requires(const result_of<X>& e) { tsp::request::parse(e); };
    template<class X> concept whole_tsp_response = requires(const result_of<X>& e) { tsp::response::parse<X, io::error>(e); };
    template<class X> concept plain_tsp_response = requires(const result_of<X>& e) { tsp::response::parse(e); };
    template<class X> concept whole_cades_extend =
        requires(const result_of<X>& e, const crypto::esig::sign_options& o) { cades::extend<X, io::error>(e, o); };
    template<class X> concept plain_cades_extend = requires(const result_of<X>& e, const crypto::esig::sign_options& o) { cades::extend(e, o); };
    template<class X> concept whole_cades_extend_detached = requires(const result_of<X>& e, span<const byte> c, const crypto::esig::sign_options& o) {
        cades::extend_detached<X, io::error>(e, c, o);
    };
    template<class X> concept plain_cades_extend_detached =
        requires(const result_of<X>& e, span<const byte> c, const crypto::esig::sign_options& o) { cades::extend_detached(e, c, o); };
    template<class X> concept whole_cades_verify = requires(const result_of<X>& e) { cades::verify<X, io::error>(e); };
    template<class X> concept plain_cades_verify = requires(const result_of<X>& e) { cades::verify(e); };
    template<class X> concept whole_cades_verify_detached =
        requires(const result_of<X>& e, span<const byte> c) { cades::verify_detached<X, io::error>(e, c); };
    template<class X> concept plain_cades_verify_detached = requires(const result_of<X>& e, span<const byte> c) { cades::verify_detached(e, c); };
    template<class X> concept whole_from_pkcs8_der =
        requires(const result_of<X>& e, span<const byte> p) { ed_key::from_pkcs8_der<ed_key, X, io::error>(e, p); };
    template<class X> concept plain_from_pkcs8_der = requires(const result_of<X>& e, span<const byte> p) { ed_key::from_pkcs8_der(e, p); };
    template<class X> concept whole_from_pkcs8_der_o = requires(const result_of<X>& e, span<const byte> p, const pkcs8::options& o) {
        ed_key::from_pkcs8_der<ed_key, X, io::error>(e, p, o);
    };
    template<class X> concept plain_from_pkcs8_der_o =
        requires(const result_of<X>& e, span<const byte> p, const pkcs8::options& o) { ed_key::from_pkcs8_der(e, p, o); };
    // core: string's bytes constructor (explicit)
    template<class X> concept whole_string = std::is_constructible_v<string, const result_of<X>&>;
    // txt: the elements pairs
    template<class X> concept whole_multi_searcher = std::is_constructible_v<txt::multi_searcher, const result_of<X>&>;
    template<class X> concept whole_regex_set = requires(const result_of<X>& e) { txt::regex_set::compile<X, io::error>(e); };
    template<class X> concept plain_regex_set = requires(const result_of<X>& e) { txt::regex_set::compile(e); };
    template<class X> concept whole_value = std::is_constructible_v<txt::value, const result_of<X>&>;
    template<class X> concept whole_list = std::is_constructible_v<txt::list, const result_of<X>&>;
    // -- end of the forms

    // An expected of every member of family::bytes, and of nothing outside it
#define SGCL_EVERY_MEMBER(C)                                                                                                 \
    (C<vector<byte>> && C<string> && C<string_slice> && C<slice<const byte>> && C<own_bytes> && C<sgcl::array<byte, 4>> && \
     C<span_only> && C<dynamic_array<byte>> && C<inplace_vector<byte, 4>> && C<vendor::blob>)
#define SGCL_NO_OUTSIDER(C) (!C<std::string> && !C<slice<byte>> && !C<std::vector<byte>> && !C<undeclared_bytes> && !C<int>)
#define SGCL_EXACTLY_THE_FAMILY(C) (SGCL_EVERY_MEMBER(C) && SGCL_NO_OUTSIDER(C))

    // The forms themselves: exactly the family's members
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_decode_frames));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_gif_frames));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_png_frames));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_webp_frames));
    static_assert(SGCL_EVERY_MEMBER(whole_mqtt_message) && SGCL_EVERY_MEMBER(whole_mqtt_message_4) && SGCL_EVERY_MEMBER(whole_nats_message));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_mqtt_publish));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_mqtt_async_publish));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_nats_publish));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_nats_async_publish));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_nats_request));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_nats_async_request));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_nats_respond));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_nats_async_respond));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_amqp_publish));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_amqp_async_publish));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_amqp_bytes));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_zip_from));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_zip_from_limits));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_zip_from_options));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_7z_from));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_7z_from_limits));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_7z_from_options));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_compound_read));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_decrypt_package));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_encrypt_package));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_cms_verify));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_cms_verify_o));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_cms_verify_detached));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_cms_verify_detached_o));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_cms_decrypt));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_pkcs12_parse));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_pkcs12_parse_o));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_pkcs8_decrypt));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_tsp_request));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_tsp_response));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_cades_extend));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_cades_extend_detached));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_cades_verify));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_cades_verify_detached));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_from_pkcs8_der));
    static_assert(SGCL_EXACTLY_THE_FAMILY(whole_from_pkcs8_der_o));
    // string's pair takes bytes that are not a text: a text's expected is the
    // string's own copy (through the value's conversion), as before
    static_assert(whole_string<vector<byte>> && whole_string<slice<const byte>> && whole_string<own_bytes> && whole_string<sgcl::array<byte, 4>> &&
                  whole_string<span_only> && whole_string<dynamic_array<byte>> && whole_string<inplace_vector<byte, 4>> &&
                  whole_string<vendor::blob>);
    static_assert(whole_string<string> && whole_string<string_slice>);   // through the conversion to string, unchanged
    static_assert(!whole_string<undeclared_bytes> && !whole_string<int>);
    // The elements pairs
    static_assert(whole_multi_searcher<vector<string>> && whole_multi_searcher<slice<const string>> && whole_multi_searcher<dynamic_array<string>> &&
                  whole_multi_searcher<own_strings>);
    static_assert(whole_regex_set<vector<string>> && whole_regex_set<slice<const string>> && whole_regex_set<dynamic_array<string>> &&
                  whole_regex_set<own_strings>);
    static_assert(!whole_regex_set<std::span<const string>> && !whole_regex_set<vector<int>> && !whole_regex_set<int>);
    static_assert(whole_value<vector<txt::value>> && whole_value<slice<const txt::value>> && whole_value<own_values>);
    static_assert(whole_list<vector<txt::value>> && whole_list<slice<const txt::value>> && whole_list<own_values>);
    // value's form is explicit, unlike its member form: an expected still
    // converts to a value through the expected's conversion of its value (a
    // copy into the list, as the member form makes), and the two do not
    // compete (an implicit form made `value v = e` ambiguous)
    static_assert(std::is_convertible_v<const result_of<vector<txt::value>>&, txt::value>);
    static_assert(std::is_convertible_v<result_of<vector<txt::value>>, txt::value>);
    static_assert(!std::is_convertible_v<const result_of<vector<txt::value>>&, txt::list>);    // list's is explicit
    static_assert(!std::is_convertible_v<const result_of<vector<string>>&, txt::multi_searcher>);
    static_assert(!std::is_convertible_v<const result_of<vector<byte>>&, string>);             // string's is explicit

    // The calls as written: every member taken, and an expected of a type
    // outside the family where it went before (the span form; the text form
    // for a std::string where the pair has one; nowhere otherwise)
    static_assert(SGCL_EVERY_MEMBER(plain_decode_frames) && SGCL_EVERY_MEMBER(plain_gif_frames) && SGCL_EVERY_MEMBER(plain_png_frames) &&
                  SGCL_EVERY_MEMBER(plain_webp_frames));
    static_assert(SGCL_EVERY_MEMBER(plain_mqtt_publish) && SGCL_EVERY_MEMBER(plain_mqtt_async_publish) && SGCL_EVERY_MEMBER(plain_nats_publish) &&
                  SGCL_EVERY_MEMBER(plain_nats_async_publish) && SGCL_EVERY_MEMBER(plain_nats_request) && SGCL_EVERY_MEMBER(plain_nats_async_request) &&
                  SGCL_EVERY_MEMBER(plain_nats_respond) && SGCL_EVERY_MEMBER(plain_nats_async_respond) && SGCL_EVERY_MEMBER(plain_amqp_publish) &&
                  SGCL_EVERY_MEMBER(plain_amqp_async_publish) && SGCL_EVERY_MEMBER(plain_amqp_bytes));
    static_assert(SGCL_EVERY_MEMBER(plain_zip_from) && SGCL_EVERY_MEMBER(plain_zip_from_limits) && SGCL_EVERY_MEMBER(plain_zip_from_options) &&
                  SGCL_EVERY_MEMBER(plain_7z_from) && SGCL_EVERY_MEMBER(plain_7z_from_limits) && SGCL_EVERY_MEMBER(plain_7z_from_options));
    static_assert(SGCL_EVERY_MEMBER(plain_compound_read) && SGCL_EVERY_MEMBER(plain_decrypt_package) && SGCL_EVERY_MEMBER(plain_encrypt_package));
    static_assert(SGCL_EVERY_MEMBER(plain_cms_verify) && SGCL_EVERY_MEMBER(plain_cms_verify_o) && SGCL_EVERY_MEMBER(plain_cms_verify_detached) &&
                  SGCL_EVERY_MEMBER(plain_cms_verify_detached_o) && SGCL_EVERY_MEMBER(plain_cms_decrypt) && SGCL_EVERY_MEMBER(plain_pkcs12_parse) &&
                  SGCL_EVERY_MEMBER(plain_pkcs12_parse_o) && SGCL_EVERY_MEMBER(plain_pkcs8_decrypt) && SGCL_EVERY_MEMBER(plain_tsp_request) &&
                  SGCL_EVERY_MEMBER(plain_tsp_response) && SGCL_EVERY_MEMBER(plain_cades_extend) && SGCL_EVERY_MEMBER(plain_cades_extend_detached) &&
                  SGCL_EVERY_MEMBER(plain_cades_verify) && SGCL_EVERY_MEMBER(plain_cades_verify_detached) && SGCL_EVERY_MEMBER(plain_from_pkcs8_der) &&
                  SGCL_EVERY_MEMBER(plain_from_pkcs8_der_o));
    // A std::vector<byte> and a slice<byte> (not members) still go to the span form
#define SGCL_SPAN_FORM_TAKES(C) (C<std::vector<byte>> && C<slice<byte>> && !C<undeclared_bytes> && !C<int>)
    static_assert(SGCL_SPAN_FORM_TAKES(plain_decode_frames) && SGCL_SPAN_FORM_TAKES(plain_gif_frames) && SGCL_SPAN_FORM_TAKES(plain_png_frames) &&
                  SGCL_SPAN_FORM_TAKES(plain_webp_frames) && SGCL_SPAN_FORM_TAKES(plain_mqtt_publish) && SGCL_SPAN_FORM_TAKES(plain_mqtt_async_publish) &&
                  SGCL_SPAN_FORM_TAKES(plain_nats_publish) && SGCL_SPAN_FORM_TAKES(plain_nats_async_publish) && SGCL_SPAN_FORM_TAKES(plain_nats_request) &&
                  SGCL_SPAN_FORM_TAKES(plain_nats_async_request) && SGCL_SPAN_FORM_TAKES(plain_nats_respond) &&
                  SGCL_SPAN_FORM_TAKES(plain_nats_async_respond) && SGCL_SPAN_FORM_TAKES(plain_amqp_publish) &&
                  SGCL_SPAN_FORM_TAKES(plain_amqp_async_publish) && SGCL_SPAN_FORM_TAKES(plain_amqp_bytes));
    static_assert(SGCL_SPAN_FORM_TAKES(plain_zip_from) && SGCL_SPAN_FORM_TAKES(plain_zip_from_limits) && SGCL_SPAN_FORM_TAKES(plain_zip_from_options) &&
                  SGCL_SPAN_FORM_TAKES(plain_7z_from) && SGCL_SPAN_FORM_TAKES(plain_7z_from_limits) && SGCL_SPAN_FORM_TAKES(plain_7z_from_options) &&
                  SGCL_SPAN_FORM_TAKES(plain_compound_read) && SGCL_SPAN_FORM_TAKES(plain_decrypt_package) &&
                  SGCL_SPAN_FORM_TAKES(plain_encrypt_package));
    static_assert(SGCL_SPAN_FORM_TAKES(plain_cms_verify) && SGCL_SPAN_FORM_TAKES(plain_cms_verify_o) && SGCL_SPAN_FORM_TAKES(plain_cms_verify_detached) &&
                  SGCL_SPAN_FORM_TAKES(plain_cms_verify_detached_o) && SGCL_SPAN_FORM_TAKES(plain_cms_decrypt) &&
                  SGCL_SPAN_FORM_TAKES(plain_pkcs12_parse) && SGCL_SPAN_FORM_TAKES(plain_pkcs12_parse_o) && SGCL_SPAN_FORM_TAKES(plain_pkcs8_decrypt) &&
                  SGCL_SPAN_FORM_TAKES(plain_tsp_request) && SGCL_SPAN_FORM_TAKES(plain_tsp_response) && SGCL_SPAN_FORM_TAKES(plain_cades_extend) &&
                  SGCL_SPAN_FORM_TAKES(plain_cades_extend_detached) && SGCL_SPAN_FORM_TAKES(plain_cades_verify) &&
                  SGCL_SPAN_FORM_TAKES(plain_cades_verify_detached) && SGCL_SPAN_FORM_TAKES(plain_from_pkcs8_der) &&
                  SGCL_SPAN_FORM_TAKES(plain_from_pkcs8_der_o));
    static_assert(std::is_constructible_v<mqtt::message, const string&, const result_of<std::vector<byte>>&> &&
                  std::is_constructible_v<nats::message, const string&, const result_of<slice<byte>>&> &&
                  std::is_constructible_v<string, const result_of<std::vector<byte>>&>);
    // A std::string: to the text form where the pair has one (copied, as
    // before), refused where it has none
    static_assert(plain_mqtt_publish<std::string> && plain_mqtt_async_publish<std::string> && plain_nats_publish<std::string> &&
                  plain_nats_async_publish<std::string> && plain_nats_request<std::string> && plain_nats_async_request<std::string> &&
                  plain_nats_respond<std::string> && plain_nats_async_respond<std::string> && plain_amqp_publish<std::string> &&
                  plain_amqp_async_publish<std::string> && plain_amqp_bytes<std::string>);
    static_assert(std::is_constructible_v<mqtt::message, const string&, const result_of<std::string>&> &&
                  std::is_constructible_v<nats::message, const string&, const result_of<std::string>&>);
    static_assert(!plain_decode_frames<std::string> && !plain_gif_frames<std::string> && !plain_png_frames<std::string> &&
                  !plain_webp_frames<std::string> && !plain_zip_from<std::string> && !plain_7z_from<std::string> &&
                  !plain_compound_read<std::string> && !plain_decrypt_package<std::string> && !plain_encrypt_package<std::string> &&
                  !plain_cms_verify<std::string> && !plain_cms_decrypt<std::string> && !plain_pkcs12_parse<std::string> &&
                  !plain_pkcs8_decrypt<std::string> && !plain_tsp_request<std::string> && !plain_tsp_response<std::string> &&
                  !plain_cades_extend<std::string> && !plain_cades_verify<std::string> && !plain_from_pkcs8_der<std::string>);
    // An elements pair: contiguous elements outside the family (a span)
    // through the span form
    static_assert(plain_regex_set<std::span<const string>> && std::is_constructible_v<txt::multi_searcher, const result_of<std::span<const string>>&> &&
                  std::is_constructible_v<txt::value, const result_of<std::span<const txt::value>>&>);

    // Not noexcept: value() throws
    static_assert(!noexcept(codec::decode_frames(std::declval<const result_of<vector<byte>>&>())));
    static_assert(!noexcept(codec::gif::frames(std::declval<const result_of<vector<byte>>&>())));
    static_assert(!noexcept(zip::archive::from(std::declval<const result_of<vector<byte>>&>())));
    static_assert(!noexcept(cms::verify(std::declval<const result_of<vector<byte>>&>())));
    static_assert(!noexcept(tsp::request::parse(std::declval<const result_of<vector<byte>>&>())));
    static_assert(!noexcept(amqp::field::bytes(std::declval<const result_of<vector<byte>>&>())));
    static_assert(!noexcept(encoding::compound_file::read(std::declval<const result_of<vector<byte>>&>())));
    static_assert(!noexcept(txt::regex_set::compile(std::declval<const result_of<vector<string>>&>())));
    static_assert(!std::is_nothrow_constructible_v<mqtt::message, const string&, const result_of<vector<byte>>&>);
    static_assert(!std::is_nothrow_constructible_v<txt::value, const result_of<vector<txt::value>>&>);
    // ... where the member form itself is
    static_assert(noexcept(codec::decode_frames(std::declval<const vector<byte>&>())));
    static_assert(noexcept(cms::verify(std::declval<const vector<byte>&>())));

#undef SGCL_SPAN_FORM_TAKES
#undef SGCL_EXACTLY_THE_FAMILY
#undef SGCL_NO_OUTSIDER
#undef SGCL_EVERY_MEMBER

    // A path that does not open, and the message of its error
    constexpr const char* missing = "/nonexistent/sgcl-expected-forms";

    std::string missing_message() {
        return std::string(io::read_file(missing).error().message().as_string_view());
    }

    // f() throws bad_expected_access<io::error> with the error's message
    template<class F>
    void throws_the_error(const char* what, F f) {
        try {
            f();
            ADD_FAILURE() << what << ": nothing thrown";
        } catch (const bad_expected_access<io::error>& x) {
            EXPECT_EQ(std::string(x.what()), missing_message()) << what;
        } catch (...) {
            ADD_FAILURE() << what << ": another exception";
        }
    }

    // The outcome of an expected result: "value", or the error's message
    template<class R>
    std::string outcome(const R& r) {
        if (r) {
            return "value";
        }
        return std::string(r.error().message().as_string_view());
    }

    vector<byte> garbage(size_t n) {
        vector<byte> v;
        v.resize(n);
        for (size_t i = 0; i < n; ++i) {
            v[i] = byte(uint8_t(i * 37 + 11));
        }
        return v;
    }
}

TEST(ExpectedForms_Tests, AnErrorIsThrownWithItsMessage) {
    ASSERT_FALSE(io::read_file(missing));
    ASSERT_FALSE(missing_message().empty());
    const mqtt::client mc;
    const nats::client nc;
    const amqp::channel ch;
    const nats::message to;
    const string pem = io::read_text((source_root() / "tests/net/tls_testdata/ca.pem").string()).value();
    const crypto::x509::certificate cert = crypto::x509::certificate::from_pem(pem.as_string_view()).value();
    const crypto::x509::signing_key key(ed_key::generate());
    const span<const byte> none;
    throws_the_error("decode_frames", [] { (void)codec::decode_frames(io::read_file(missing)); });
    throws_the_error("gif::frames", [] { (void)codec::gif::frames(io::read_file(missing)); });
    throws_the_error("png::frames", [] { (void)codec::png::frames(io::read_file(missing)); });
    throws_the_error("webp::frames", [] { (void)codec::webp::frames(io::read_file(missing)); });
    throws_the_error("mqtt::message", [] { (void)mqtt::message("t", io::read_file(missing)); });
    throws_the_error("mqtt::message 4", [] { (void)mqtt::message("t", io::read_file(missing), mqtt::qos::at_least_once, true); });
    throws_the_error("nats::message", [] { (void)nats::message("s", io::read_file(missing)); });
    throws_the_error("mqtt publish", [&] { (void)mc.publish("t", io::read_file(missing)); });
    throws_the_error("mqtt async_publish", [&] { (void)mc.async_publish("t", io::read_file(missing)); });
    throws_the_error("nats publish", [&] { (void)nc.publish("s", io::read_file(missing)); });
    throws_the_error("nats async_publish", [&] { (void)nc.async_publish("s", io::read_file(missing)); });
    throws_the_error("nats request", [&] { (void)nc.request("s", io::read_file(missing)); });
    throws_the_error("nats async_request", [&] { (void)nc.async_request("s", io::read_file(missing)); });
    throws_the_error("nats respond", [&] { (void)nc.respond(to, io::read_file(missing)); });
    throws_the_error("nats async_respond", [&] { (void)nc.async_respond(to, io::read_file(missing)); });
    throws_the_error("amqp publish", [&] { (void)ch.publish("x", "k", io::read_file(missing)); });
    throws_the_error("amqp async_publish", [&] { (void)ch.async_publish("x", "k", io::read_file(missing)); });
    throws_the_error("amqp field::bytes", [] { (void)amqp::field::bytes(io::read_file(missing)); });
    throws_the_error("zip from", [] { (void)zip::archive::from(io::read_file(missing)); });
    throws_the_error("zip from limits", [] { (void)zip::archive::from(io::read_file(missing), compress::limits{}); });
    throws_the_error("zip from options", [] { (void)zip::archive::from(io::read_file(missing), zip::options{}); });
    throws_the_error("7z from", [] { (void)sevenzip::archive::from(io::read_file(missing)); });
    throws_the_error("7z from limits", [] { (void)sevenzip::archive::from(io::read_file(missing), compress::limits{}); });
    throws_the_error("7z from options", [] { (void)sevenzip::archive::from(io::read_file(missing), sevenzip::options{}); });
    throws_the_error("compound_file::read", [] { (void)encoding::compound_file::read(io::read_file(missing)); });
    throws_the_error("decrypt_package", [] { (void)office::decrypt_package(io::read_file(missing), crypto::secret_text("pw")); });
    throws_the_error("encrypt_package", [] { (void)office::encrypt_package(io::read_file(missing), crypto::secret_text("pw")); });
    throws_the_error("cms::verify", [] { (void)cms::verify(io::read_file(missing)); });
    throws_the_error("cms::verify o", [] { (void)cms::verify(io::read_file(missing), cms::verify_options{}); });
    throws_the_error("cms::verify_detached", [&] { (void)cms::verify_detached(io::read_file(missing), none); });
    throws_the_error("cms::verify_detached o", [&] { (void)cms::verify_detached(io::read_file(missing), none, cms::verify_options{}); });
    throws_the_error("cms::decrypt", [&] { (void)cms::decrypt(io::read_file(missing), cert, key); });
    throws_the_error("pkcs12::parse", [&] { (void)crypto::pkcs12::parse(io::read_file(missing), none); });
    throws_the_error("pkcs12::parse o", [&] { (void)crypto::pkcs12::parse(io::read_file(missing), none, crypto::pkcs12::options{}); });
    throws_the_error("pkcs8::decrypt", [&] { (void)pkcs8::decrypt(io::read_file(missing), none); });
    throws_the_error("tsp::request::parse", [] { (void)tsp::request::parse(io::read_file(missing)); });
    throws_the_error("tsp::response::parse", [] { (void)tsp::response::parse(io::read_file(missing)); });
    throws_the_error("cades::extend", [] { (void)cades::extend(io::read_file(missing), crypto::esig::sign_options{}); });
    throws_the_error("cades::extend_detached", [&] { (void)cades::extend_detached(io::read_file(missing), none, crypto::esig::sign_options{}); });
    throws_the_error("cades::verify", [] { (void)cades::verify(io::read_file(missing)); });
    throws_the_error("cades::verify_detached", [&] { (void)cades::verify_detached(io::read_file(missing), none); });
    throws_the_error("from_pkcs8_der", [&] { (void)ed_key::from_pkcs8_der(io::read_file(missing), none); });
    throws_the_error("from_pkcs8_der o", [&] { (void)ed_key::from_pkcs8_der(io::read_file(missing), none, pkcs8::options{}); });
    throws_the_error("string", [] { (void)string(io::read_file(missing)); });
    const expected<vector<string>, io::error> no_strings = unexpected(io::read_file(missing).error());
    const expected<vector<txt::value>, io::error> no_values = unexpected(io::read_file(missing).error());
    throws_the_error("multi_searcher", [&] { (void)txt::multi_searcher(no_strings); });
    throws_the_error("regex_set::compile", [&] { (void)txt::regex_set::compile(no_strings); });
    throws_the_error("value", [&] { (void)txt::value(no_values); });
    throws_the_error("list", [&] { (void)txt::list(no_values); });
}

// f(e) answers as f(*e): the same outcome (a value, or the same error) on
// bytes that do not read and on bytes that do
TEST(ExpectedForms_Tests, TheResultIsThatOfTheValue) {
    const vector<byte> junk = garbage(4096);
    const result_of<vector<byte>> e = junk;
    const span<const byte> none;
    const span<const byte> pw(reinterpret_cast<const byte*>("pw"), 2);
    EXPECT_EQ(outcome(codec::decode_frames(e)), outcome(codec::decode_frames(*e)));
    EXPECT_EQ(outcome(codec::gif::frames(e)), outcome(codec::gif::frames(*e)));
    EXPECT_EQ(outcome(codec::png::frames(e)), outcome(codec::png::frames(*e)));
    EXPECT_EQ(outcome(codec::webp::frames(e)), outcome(codec::webp::frames(*e)));
    EXPECT_EQ(outcome(zip::archive::from(e)), outcome(zip::archive::from(*e)));
    EXPECT_EQ(outcome(sevenzip::archive::from(e, compress::limits{})), outcome(sevenzip::archive::from(*e, compress::limits{})));
    EXPECT_EQ(outcome(encoding::compound_file::read(e)), outcome(encoding::compound_file::read(*e)));
    EXPECT_EQ(outcome(office::decrypt_package(e, crypto::secret_text("pw"))), outcome(office::decrypt_package(*e, crypto::secret_text("pw"))));
    EXPECT_EQ(outcome(office::encrypt_package(e, crypto::secret_text("pw"))), outcome(office::encrypt_package(*e, crypto::secret_text("pw"))));
    EXPECT_EQ(outcome(cms::verify(e)), outcome(cms::verify(*e)));
    EXPECT_EQ(outcome(cms::verify_detached(e, none)), outcome(cms::verify_detached(*e, none)));
    EXPECT_EQ(outcome(crypto::pkcs12::parse(e, pw)), outcome(crypto::pkcs12::parse(*e, pw)));
    EXPECT_EQ(outcome(cades::verify(e)), outcome(cades::verify(*e)));
    EXPECT_EQ(outcome(cades::extend(e, crypto::esig::sign_options{})), outcome(cades::extend(*e, crypto::esig::sign_options{})));
    EXPECT_EQ(outcome(tsp::response::parse(e)), outcome(tsp::response::parse(*e)));
    // members without an as_slice() of their own, copied once by the member
    // form: an inplace_vector and a vendor's type joined by family_traits
    const result_of<vendor::blob> blob = vendor::blob{};
    EXPECT_EQ(outcome(zip::archive::from(blob)), outcome(zip::archive::from(*blob)));
    EXPECT_EQ(mqtt::message("t", blob).payload.size(), 4u);
    inplace_vector<byte, 4> four;
    four.push_back(byte('a'));
    const result_of<inplace_vector<byte, 4>> small = four;
    EXPECT_EQ(nats::message("s", small).data.size(), 1u);
    EXPECT_EQ(outcome(cms::verify(small)), outcome(cms::verify(*small)));
    // bytes that read: a time-stamp request, an encrypted PKCS #8 key
    const vector<byte> digest = garbage(32);
    const result_of<vector<byte>> request = tsp::request::of_digest(crypto::hash_id::sha256, digest.as_span()).to_der();
    const auto r1 = tsp::request::parse(request);
    ASSERT_TRUE(r1);
    EXPECT_EQ(r1->to_der(), *request);
    const ed_key k = ed_key::generate();
    const result_of<vector<byte>> sealed = k.to_pkcs8_der(pw);
    const auto plain = pkcs8::decrypt(sealed, pw);
    ASSERT_TRUE(plain);
    const auto back = ed_key::from_pkcs8_der(sealed, pw);
    ASSERT_TRUE(back);
    EXPECT_TRUE(back->public_key() == k.public_key());
    EXPECT_TRUE(ed_key::from_pkcs8_der(sealed, pw, pkcs8::options{}));
    // string's bytes, an expected's as the value's
    const result_of<vector<byte>> text = vector<byte>(from_range, string("text").as_span());
    EXPECT_EQ(string(text), "text");
    // the elements pairs
    const expected<vector<string>, io::error> words = vector<string>{string("ab"), string("cd")};
    const txt::multi_searcher m(words);
    EXPECT_TRUE(m.find("xxcd"));
    const auto set = txt::regex_set::compile(words);
    ASSERT_TRUE(set);
    const expected<vector<txt::value>, io::error> values = vector<txt::value>{txt::value(1), txt::value(2)};
    const txt::value v = values;
    const txt::list l(values);
    EXPECT_EQ(v.size(), 2u);
    EXPECT_EQ(l.size(), 2u);
}
