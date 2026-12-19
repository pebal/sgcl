//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the canonical forms, the
// signing and the checks of sgcl/crypto/xmldsig.h that its source and the
// white-box tests call
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/xmldsig.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/xml.h>

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::crypto::xmldsig {
    namespace detail {
        using namespace sgcl::crypto::detail;
        using encoding::xml;

        inline constexpr std::string_view ns = "http://www.w3.org/2000/09/xmldsig#";
        inline constexpr std::string_view exc_c14n = "http://www.w3.org/2001/10/xml-exc-c14n#";
        inline constexpr std::string_view enveloped = "http://www.w3.org/2000/09/xmldsig#enveloped-signature";
        inline constexpr std::string_view sha256_uri = "http://www.w3.org/2001/04/xmlenc#sha256";
        inline constexpr std::string_view rsa_sha256 = "http://www.w3.org/2001/04/xmldsig-more#rsa-sha256";
        inline constexpr std::string_view ecdsa_sha256 = "http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha256";
        inline constexpr std::string_view c14n_10 = "http://www.w3.org/TR/2001/REC-xml-c14n-20010315";

        inline error fail(errc code, const std::string& why) {
            return error(code, string(why));
        }

        inline std::string b64(const unsigned char* p, size_t n) {
            auto s = encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(p), n));
            return std::string(s.as_string_view());
        }

        // base64 of an element's text, its white space (line breaks of a
        // signature's value) dropped
        SGCL_API bool unb64(const string& text, std::vector<unsigned char>& out);

        inline bool is_ds(const xml& n, std::string_view local) {
            return n.is_element() && n.namespace_uri().as_string_view() == ns && n.local_name().as_string_view() == local;
        }

        // The element children of n
        SGCL_API vector<xml> elements(const xml& n);

        SGCL_API xml first_ds(const xml& n, std::string_view local);

        // Every element of the tree with its path (the indices of the
        // children from the document element down), depth first
        template<class F>
        void walk(const xml& n, std::vector<size_t>& path, F&& f, int depth = 0) {
            if (depth > 512) {
                return;
            }
            f(n, path);
            const auto children = n.children();
            for (size_t i = 0; i < children.size(); ++i) {
                if (children[i].is_element()) {
                    path.push_back(i);
                    walk(children[i], path, f, depth + 1);
                    path.pop_back();
                }
            }
        }

        // The elements whose ID (one of the attribute names) is id: their
        // count and the first one's node and path
        SGCL_API size_t find_id(const xml& root, const string& id, const vector<string>& attrs, xml& found, std::vector<size_t>& at);

        inline bool path_within(const std::vector<size_t>& inner, const std::vector<size_t>& outer) {
            return inner.size() >= outer.size() && std::equal(outer.begin(), outer.end(), inner.begin());
        }

        // The canonical form a URI of CanonicalizationMethod or of a
        // Transform names; nullopt for one the module does not take
        inline optional<xml::canonical_options> canonical(const string& uri) {
            return xml::canonical_algorithm(uri);
        }

        // The bytes of node (the document element itself, or an element of
        // its tree) canonicalized by o, with exclude left out when it exists
        SGCL_API string canonical_of(const xml& root, const xml& node, xml::canonical_options o, const xml& exclude);

        // The same of the node at path (the indices of the children from the
        // document element down, as walk and find_id give them): its
        // ancestors taken on the way down (encoding's xml_canonical_under),
        // so that the cost is the path's and the subtree's, not the
        // document's as canonical_of's walk from the root. Each of a
        // signature's many subtrees (XAdES's unsigned properties, its
        // ds:Objects) canonicalized from the root made the archive input
        // quadratic (the review of c1-g13's C1)
        SGCL_API string canonical_at(const xml& root, const std::vector<size_t>& path, xml::canonical_options o, const xml& exclude);

        // The bytes of the whole document, URI="" (XML Signature §4.4.3.3:
        // the document's nodes but its comments): the instructions before
        // and after the document element with the element itself, by o,
        // with exclude (an enveloped Signature) left out when it exists;
        // root the tree read from text
        SGCL_API expected<string, error> canonical_document(const string& text, const xml& root, xml::canonical_options o, const xml& exclude);

        SGCL_API std::string escape_attribute(std::string_view s);

        // A signing key, behind the two types: the URI of its
        // SignatureMethod and the signature of the canonical SignedInfo
        struct Signer {
            std::string_view method;
            const rsa::private_key* rsa = nullptr;
            const p256::private_key* ec = nullptr;

            SGCL_API std::vector<unsigned char> sign(const string& signed_info) const;
        };

        // A verification key, behind the three ways one is given
        struct Checker {
            optional<rsa::public_key> rsa;
            optional<p256::public_key> ec;

            SGCL_API expected<void, error> check(const string& method, const string& signed_info, const std::vector<unsigned char>& sig) const;
        };

        // <ds:SignedInfo> with one Reference, as text in the namespace of a
        // Signature that declares ds
        SGCL_API std::string signed_info(std::string_view method, const std::string& uri, bool envelope, const std::string& digest);

        SGCL_API std::string key_info(const sign_options& o);

        // The offset in text the Signature goes to: before the document
        // element's end tag, or after its child named after
        SGCL_API expected<size_t, error> insertion_point(const string& text, const string& after);

        SGCL_API expected<string, error> sign_enveloped(const string& document, const Signer& signer, const sign_options& o);

        SGCL_API string sign_detached(span<const byte> data, string_view uri, const Signer& signer, const sign_options& o);

        // A SignedInfo's parts: the canonical form of itself, the method,
        // the references (URI, transforms, digest)
        struct Reference {
            string uri;
            bool enveloped = false;
            optional<xml::canonical_options> c14n;   // the last transform's, or none
            std::vector<unsigned char> digest;
        };

        struct SignedInfo {
            xml node;
            xml::canonical_options c14n;
            string method;
            vector<Reference> references;   // managed: a Reference holds tracked words
        };

        // The most prefixes an InclusiveNamespaces list may name: a signer's
        // names a handful, and the list is read before the signature is
        // checked (the canonical form looks at the whole list only at the
        // apex, below it each declaration against the sorted list)
        inline constexpr size_t max_inclusive_prefixes = 64;

        // The InclusiveNamespaces PrefixList of exclusive C14N (Exclusive XML
        // Canonicalization §3, the element in its namespace) a
        // canonicalization element carries, a CanonicalizationMethod's or a
        // Transform's, added to its options: the prefixes, apart by white
        // space. False for more than max_inclusive_prefixes
        SGCL_API bool read_prefix_list(const xml& method, xml::canonical_options& c);

        SGCL_API expected<SignedInfo, error> read_signed_info(const xml& sig, size_t max_references);

        SGCL_API expected<std::vector<unsigned char>, error> signature_value(const xml& sig);

        SGCL_API expected<verified, error> verify(const string& document, const Checker& key, const verify_options& o);

        SGCL_API expected<void, error> verify_detached(const string& signature, span<const byte> data, const Checker& key);

        SGCL_API expected<Checker, error> checker_of(const x509::certificate& c);
    }
}
