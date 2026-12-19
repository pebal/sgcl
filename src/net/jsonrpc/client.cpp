//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/jsonrpc/client.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/jsonrpc/error.h>
#include <sgcl/net/jsonrpc/peer.h>

#include <sgcl/net/jsonrpc/client.h>
#include <sgcl/encoding/json.h>
#include <src/encoding/detail/kind_values.h>
#include <src/net/jsonrpc/client_state.h>
#include <src/net/http/detail/client_use.h>
#include <algorithm>
#include <string>
#include <utility>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net::jsonrpc {
    client::client(const string& url)
    : client(url, http::client()) {
        _s->own_client = true;   // made here: closed by close()
    }

    client::client(const string& url, const http::client& h)
    : _s(make_tracked<detail::RpcClientState>()) {
        _s->url = url;
        _s->cfg = http::detail::ClientAccess::settings(h);
        _s->http = h;
        _s->http.credentials.reset();   // the settings hold them, closed by close()
    }

    void client::close() const {
        detail::RpcClientState& s = *_state();   // an empty handle: logic_error here
        // the credentials zeroed, at once or by the call copying them beside
        // this, and the pool's spaces answered with them dropped; a client
        // made here closed whole, one the program gave left to it, its idle
        // connections closed (DESIGN 1351)
        http::detail::close_settings(*http::detail::ClientAccess::pool(s.http), *s.cfg);
        if (s.own_client) {
            s.http.close();
        } else {
            s.http.close_idle_connections();
        }
    }

    auto client::_post(tracked_ptr<detail::RpcClientState> s, string body, string op, bool empty_ok) noexcept -> async::task<expected<string, io::error>> {
        http::request req(string("POST"), s->url);
        req.set_header(string("Content-Type"), string("application/json"));
        req.set_body(body);
        auto sent = http::detail::send_with(s->cfg, http::detail::ClientAccess::pool(s->http), req);
        if (!sent) {
            co_return unexpected(io::error(io::errc::closed, op, string("the client is closed")));   // closed: nothing sent
        }
        auto r = co_await std::move(*sent);
        if (!r) {
            co_return unexpected(r.error());
        }
        int status = r->status();
        auto text = co_await r->async_text();
        if (!text) {
            co_return unexpected(text.error());
        }
        if (status == 204 && empty_ok) {
            co_return string();
        }
        if (status != 200) {
            co_return unexpected(io::error(net::make_error_code(net::errc::http_status), op, string(std::to_string(status))));
        }
        co_return *text;
    }

    auto client::_co_call(tracked_ptr<detail::RpcClientState> s, string method, json params) noexcept -> async::task<expected<json, io::error>> {
        using namespace detail;
        int64_t id = ++s->next_id;
        string op = string::concat("jsonrpc ", method);
        auto text = co_await _post(s, rpc_request(id, method, params, false).to_string(), op, false);
        if (!text) {
            co_return unexpected(text.error());
        }
        auto msg = json::parse(*text);
        if (!msg || !msg->is_object() || encoding::detail::number_int((*msg)["id"]) != id) {
            co_return unexpected(rpc_error(errc::malformed, op, string("a response that is not the call's")));
        }
        co_return rpc_outcome(*msg, method);
    }

    auto client::_co_notify(tracked_ptr<detail::RpcClientState> s, string method, json params) noexcept -> async::task<expected<void, io::error>> {
        auto text = co_await _post(s, detail::rpc_request(0, method, params, true).to_string(), string::concat("jsonrpc ", method), true);
        if (!text) {
            co_return unexpected(text.error());
        }
        co_return expected<void, io::error>();
    }

    auto client::_co_batch(tracked_ptr<detail::RpcClientState> s, vector<batch_entry> entries) noexcept -> async::task<expected<vector<expected<json, io::error>>, io::error>> {
        using namespace detail;
        if (entries.empty()) {
            co_return vector<expected<json, io::error>>();
        }
        vector<json> requests;   // one array made of them (json::push_back copies the array whole)
        requests.reserve(entries.size());
        vector<int64_t> ids;
        for (auto& e : entries) {
            int64_t id = e.notification ? 0 : ++s->next_id;
            ids.push_back(id);
            requests.push_back(rpc_request(id, e.method, e.params, e.notification));
        }
        const json all = json::array(requests);
        bool calls = false;
        for (auto& e : entries) {
            calls |= !e.notification;
        }
        auto text = co_await _post(s, all.to_string(), string("jsonrpc batch"), !calls);
        if (!text) {
            co_return unexpected(text.error());
        }
        vector<expected<json, io::error>> out;
        if (!calls) {
            co_return out;
        }
        auto msg = json::parse(*text);
        if (msg && msg->is_object() && msg->contains(string("error"))) {
            // the batch refused whole (§6: past the server's limit of a batch): its error
            co_return unexpected(rpc_outcome(*msg, string("batch")).error());
        }
        if (!msg || !msg->is_array()) {
            co_return unexpected(rpc_error(errc::malformed, string("jsonrpc batch"), string("a response that is no array")));
        }
        // The responses by id: (id, place in the array) pairs sorted once and
        // searched for the ids this batch sent, never a table keyed by the
        // server's ids, whose buckets a server could choose (RULES 5 "Keys
        // from input"; DESIGN 1017: 80 000 colliding ids took 4.2 s). A
        // response of an id the batch did not send is passed over (the
        // specification gives the client nothing to match it to); a call
        // answered twice is errc::malformed (§6: one response per request),
        // neither of the two taken
        const auto elements = msg->elements();
        vector<pair<int64_t, size_t>> by_id;
        by_id.reserve(elements.size());
        {
            size_t at = 0;
            for (auto& r : elements) {
                if (auto id = encoding::detail::number_int(r["id"])) {
                    by_id.push_back({*id, at});
                }
                ++at;
            }
        }
        std::sort(by_id.begin(), by_id.end());
        out.reserve(entries.size());
        for (size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].notification) {
                continue;
            }
            auto it = std::lower_bound(by_id.begin(), by_id.end(), pair<int64_t, size_t>(ids[i], 0));
            if (it == by_id.end() || it->first != ids[i]) {
                out.push_back(unexpected(rpc_error(errc::malformed, string::concat("jsonrpc ", entries[i].method), string("no response of the call"))));
            } else if (it + 1 != by_id.end() && (it + 1)->first == ids[i]) {
                out.push_back(unexpected(rpc_error(errc::malformed, string::concat("jsonrpc ", entries[i].method), string("two responses of the call"))));
            } else {
                out.push_back(rpc_outcome(elements[it->second], entries[i].method));
            }
        }
        co_return out;
    }
}
