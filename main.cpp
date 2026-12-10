// Upstox Market Data Feed V3 streamer — C++20 port of the Node.js script.
//
// Deps: Boost (Asio + Beast), OpenSSL, protobuf, nlohmann/json.

#include <boost/asio.hpp>
#include <boost/asio/ssl.hpp>
#include <boost/beast.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>
#include <nlohmann/json.hpp>
#include <openssl/err.h>
#include <openssl/ssl.h>

#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "MarketDataFeedV3.pb.h"
#include "win_certs.hpp"

namespace beast     = boost::beast;
namespace http      = beast::http;
namespace websocket = beast::websocket;
namespace net       = boost::asio;
namespace ssl       = net::ssl;
using tcp  = net::ip::tcp;
using json = nlohmann::json;
using namespace std::chrono_literals;

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

static std::string trim(const std::string& s) {
    const char* ws = " \t\r\n";
    auto b = s.find_first_not_of(ws);
    if (b == std::string::npos) return {};
    auto e = s.find_last_not_of(ws);
    return s.substr(b, e - b + 1);
}

// Minimal equivalent of require('dotenv').config(): KEY=VALUE lines in ./.env.
// Variables already present in the environment are not overridden.
static void load_dotenv(const std::string& path = ".env") {
    std::ifstream in(path);
    if (!in) return;

    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;

        auto eq = line.find('=');
        if (eq == std::string::npos) continue;

        std::string key = trim(line.substr(0, eq));
        std::string val = trim(line.substr(eq + 1));
        if (val.size() >= 2 &&
            ((val.front() == '"' && val.back() == '"') ||
             (val.front() == '\'' && val.back() == '\''))) {
            val = val.substr(1, val.size() - 2);
        }
        if (std::getenv(key.c_str())) continue;
#ifdef _WIN32
        _putenv_s(key.c_str(), val.c_str());
#else
        setenv(key.c_str(), val.c_str(), 0);
#endif
    }
}

// Replacement for require("./nifty50-keys"): a JSON array of instrument keys.
static std::vector<std::string> load_instruments(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("Cannot open " + path);
    return json::parse(in).get<std::vector<std::string>>();
}

struct Url {
    std::string host, port, target;
};

static Url parse_wss_url(const std::string& url) {
    const std::string scheme = "wss://";
    if (url.rfind(scheme, 0) != 0)
        throw std::runtime_error("Unexpected feed URL: " + url);

    std::string rest = url.substr(scheme.size());
    auto split = rest.find_first_of("/?");
    std::string hostport = rest.substr(0, split);
    std::string target   = (split == std::string::npos) ? "/" : rest.substr(split);
    if (target[0] == '?') target.insert(0, "/");

    Url u;
    auto colon = hostport.find(':');
    if (colon == std::string::npos) {
        u.host = hostport;
        u.port = "443";
    } else {
        u.host = hostport.substr(0, colon);
        u.port = hostport.substr(colon + 1);
    }
    u.target = target;
    return u;
}

// Shortest-ish decimal representation, like JS String(number).
static std::string fmt_double(double v) {
    std::ostringstream os;
    os << std::setprecision(15) << v;
    return os.str();
}

// ---------------------------------------------------------------------------
// Step 1: ask Upstox for the (single-use) authorised WebSocket URL
// ---------------------------------------------------------------------------

static net::awaitable<std::string> get_authorized_uri(ssl::context& ctx,
                                                      const std::string& token) {
    const std::string host   = "api.upstox.com";
    const std::string target = "/v3/feed/market-data-feed/authorize";

    auto ex = co_await net::this_coro::executor;
    tcp::resolver resolver(ex);
    beast::ssl_stream<beast::tcp_stream> stream(ex, ctx);

    if (!SSL_set_tlsext_host_name(stream.native_handle(), host.c_str())) {
        throw beast::system_error(
            beast::error_code(static_cast<int>(::ERR_get_error()), net::error::get_ssl_category()),
            "Failed to set SNI");
    }
    stream.set_verify_callback(ssl::host_name_verification(host));

    auto endpoints = co_await resolver.async_resolve(host, "443", net::use_awaitable);
    beast::get_lowest_layer(stream).expires_after(30s);
    co_await beast::get_lowest_layer(stream).async_connect(endpoints, net::use_awaitable);
    co_await stream.async_handshake(ssl::stream_base::client, net::use_awaitable);

    http::request<http::empty_body> req{http::verb::get, target, 11};
    req.set(http::field::host, host);
    req.set(http::field::user_agent, "upstox-streamer-cpp");
    req.set(http::field::accept, "application/json");
    req.set(http::field::authorization, "Bearer " + token);

    co_await http::async_write(stream, req, net::use_awaitable);

    beast::flat_buffer buffer;
    http::response<http::string_body> res;
    co_await http::async_read(stream, buffer, res, net::use_awaitable);

    beast::error_code ignored;
    co_await stream.async_shutdown(net::redirect_error(net::use_awaitable, ignored));

    if (res.result() != http::status::ok) {
        throw std::runtime_error("Authorize failed: HTTP " +
                                 std::to_string(res.result_int()) + " " + res.body());
    }

    auto j = json::parse(res.body());
    co_return j.at("data").at("authorized_redirect_uri").get<std::string>();
}

// ---------------------------------------------------------------------------
// Step 2: decode a protobuf FeedResponse and print one row per instrument
// ---------------------------------------------------------------------------

static void handle_message(const beast::flat_buffer& buffer) {
    upstox_v3::FeedResponse resp;
    if (!resp.ParseFromArray(buffer.data().data(), static_cast<int>(buffer.size()))) {
        std::cerr << "Message decoding error: invalid protobuf payload\n";
        return;
    }

    // Market information message
    if (resp.type() == upstox_v3::market_info) return;

    for (const auto& [instrument, feed] : resp.feeds()) {
        if (!feed.has_fullfeed() || !feed.fullfeed().has_marketff()) continue;

        const auto& ff = feed.fullfeed().marketff();
        if (!ff.has_ltpc()) continue;
        const auto& ltpc = ff.ltpc();

        long long bq = 0, aq = 0;
        double bp = 0, ap = 0;
        if (ff.has_marketlevel() && ff.marketlevel().bidaskquote_size() > 0) {
            const auto& q = ff.marketlevel().bidaskquote(0);
            bq = q.bidq();
            bp = q.bidp();
            aq = q.askq();
            ap = q.askp();
        }

        std::ostringstream row;
        auto col = [&row](const std::string& s) { row << std::setw(20) << s; };
        col(instrument);                    // i
        col(std::to_string(ltpc.ltt()));    // t
        col(std::to_string(ltpc.ltq()));    // q
        col(fmt_double(ltpc.ltp()));        // p
        col(std::to_string(bq));            // bq
        col(fmt_double(bp));                // bp
        col(std::to_string(aq));            // aq
        col(fmt_double(ap));                // ap

        std::cout << row.str() << std::endl;
    }
}

// ---------------------------------------------------------------------------
// Step 3: one connected session (authorise -> connect -> subscribe -> read)
// ---------------------------------------------------------------------------

static net::awaitable<void> stream_session(ssl::context& ctx,
                                           const std::string& token,
                                           const std::vector<std::string>& instruments,
                                           int& attempts) {
    auto ex = co_await net::this_coro::executor;

    const Url url = parse_wss_url(co_await get_authorized_uri(ctx, token));

    tcp::resolver resolver(ex);
    websocket::stream<beast::ssl_stream<beast::tcp_stream>> ws(ex, ctx);

    auto endpoints = co_await resolver.async_resolve(url.host, url.port, net::use_awaitable);

    auto& tcp_layer = beast::get_lowest_layer(ws);
    tcp_layer.expires_after(30s);
    co_await tcp_layer.async_connect(endpoints, net::use_awaitable);

    if (!SSL_set_tlsext_host_name(ws.next_layer().native_handle(), url.host.c_str())) {
        throw beast::system_error(
            beast::error_code(static_cast<int>(::ERR_get_error()), net::error::get_ssl_category()),
            "Failed to set SNI");
    }
    ws.next_layer().set_verify_callback(ssl::host_name_verification(url.host));
    co_await ws.next_layer().async_handshake(ssl::stream_base::client, net::use_awaitable);

    tcp_layer.expires_never();
    ws.set_option(websocket::stream_base::timeout::suggested(beast::role_type::client));
    ws.set_option(websocket::stream_base::decorator([](websocket::request_type& req) {
        req.set(http::field::user_agent, "upstox-streamer-cpp");
    }));

    co_await ws.async_handshake(url.host, url.target, net::use_awaitable);
    std::cout << "Connected to Upstox Market Data V3" << std::endl;
    attempts = 0;  // healthy connection: reset retry counter

    // Subscribe (Upstox expects the request as a *binary* frame containing JSON)
    const json sub = {
        {"guid", "upstox-streamer-cpp"},
        {"method", "sub"},
        {"data", {{"mode", "full"}, {"instrumentKeys", instruments}}},
    };
    const std::string payload = sub.dump();
    ws.binary(true);
    co_await ws.async_write(net::buffer(payload), net::use_awaitable);

    // Receive live market updates (runs until an error / close frame throws)
    beast::flat_buffer buffer;
    for (;;) {
        buffer.consume(buffer.size());
        co_await ws.async_read(buffer, net::use_awaitable);
        handle_message(buffer);
    }
}

// ---------------------------------------------------------------------------
// Step 4: auto-reconnect loop — streamer.autoReconnect(true, 5, 20)
// ---------------------------------------------------------------------------

static net::awaitable<void> stream_forever(ssl::context& ctx,
                                           const std::string& token,
                                           const std::vector<std::string>& instruments) {
    constexpr int  kMaxRetries = 20;
    constexpr auto kInterval   = 5s;

    int attempts = 0;
    net::steady_timer timer(co_await net::this_coro::executor);

    for (;;) {
        try {
            co_await stream_session(ctx, token, instruments, attempts);
        } catch (const std::exception& e) {
            std::cerr << "WebSocket error: " << e.what() << std::endl;
        }
        std::cout << "WebSocket disconnected" << std::endl;

        if (attempts >= kMaxRetries) {
            std::cerr << "Automatic reconnection stopped" << std::endl;
            co_return;
        }
        ++attempts;
        std::cout << "Reconnecting..." << std::endl;

        timer.expires_after(kInterval);
        co_await timer.async_wait(net::use_awaitable);
    }
}

// ---------------------------------------------------------------------------

int main() {
    GOOGLE_PROTOBUF_VERIFY_VERSION;

    load_dotenv();
    const char* env_token = std::getenv("ACCESS_TOKEN");
    if (!env_token || !*env_token) {
        std::cerr << "No broker access token" << std::endl;
        return 1;
    }
    const std::string token = env_token;

    std::vector<std::string> instruments;
    try {
        instruments = load_instruments("nifty50-keys.json");
    } catch (const std::exception& e) {
        std::cerr << e.what() << std::endl;
        return 1;
    }

    ssl::context ctx(ssl::context::tls_client);
    ctx.set_default_verify_paths();
#ifdef _WIN32
    load_windows_root_certs(ctx.native_handle());  // OpenSSL on Windows has no CA bundle
#endif
    ctx.set_verify_mode(ssl::verify_peer);

    net::io_context ioc;

    // Graceful shutdown on Ctrl+C / SIGTERM
    net::signal_set signals(ioc, SIGINT, SIGTERM);
    signals.async_wait([&](const boost::system::error_code& ec, int) {
        if (ec) return;
        std::cout << "\nClosing connection..." << std::endl;
        ioc.stop();
    });

    std::cout << "Connecting to Upstox..." << std::endl;
    net::co_spawn(ioc, stream_forever(ctx, token, instruments),
                  [&](std::exception_ptr e) {
                      if (e) {
                          try { std::rethrow_exception(e); }
                          catch (const std::exception& ex) {
                              std::cerr << "Fatal: " << ex.what() << std::endl;
                          }
                      }
                      ioc.stop();
                  });

    ioc.run();
    google::protobuf::ShutdownProtobufLibrary();
    return 0;
}
