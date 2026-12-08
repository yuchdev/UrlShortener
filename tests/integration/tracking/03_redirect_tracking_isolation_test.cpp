// tracking__03 - redirect / tracking isolation (Task 06.0 subtask 05 req 7;
// threat model T-218). A commands__80-style structural guard PLUS a behavioral
// byte-identity check.
//
// Type: integration (structural source scan + the public application router).
// Scenario: (1) the redirect fast-path sources (redirect_handlers.cpp/.hpp)
// include no tracking/fingerprint/admin header and name no tracking/fingerprint
// symbol; (2) the public tracking handler sources
// (tracking_handlers.cpp/.hpp) include no command-layer/composition/admin
// header and name no command-registry symbol; (3) a redirect request produces a
// byte-identical response whether the application router was built with
// tracking enabled (a live ingest service) or disabled (null service) -
// tracking wiring never perturbs the redirect fast path. On failure first
// check: a new #include in redirect_handlers.cpp reaching into tracking/, or a
// tracking handler reaching into commands/, or the redirect handler branching
// on the tracking service.

#define BOOST_TEST_MODULE redirect_tracking_isolation
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>
#include <url_shortener/core/config.hpp>
#include <url_shortener/http/router.hpp>
#include <url_shortener/http/router_builder.hpp>
#include <url_shortener/tracking/bounded_tracking_queue.hpp>
#include <url_shortener/tracking/tracking_ingest_service.hpp>

namespace fs = std::filesystem;
namespace bhttp = boost::beast::http;
using namespace url_shortener;

namespace
{

/// @brief The project source root, or an empty path when SOURCE_DIR is not
/// defined (a direct, non-CTest run), in which case the structural cases skip.
fs::path source_root()
{
#ifdef SOURCE_DIR
    return fs::path(SOURCE_DIR);
#else
    return {};
#endif
}

/// @brief Reads a whole file into a string; empty when it cannot be opened (a
/// missing file never produces a false guard pass - the caller REQUIREs it).
std::string read_file(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

/// @brief Extracts the include target of one source line, or "" when the line
/// is not a well-formed `#include`.
std::string include_target(const std::string& line)
{
    std::size_t i = line.find_first_not_of(" \t");
    if (i == std::string::npos || line[i] != '#') {
        return {};
    }
    i = line.find_first_not_of(" \t", i + 1);
    const std::string_view keyword = "include";
    if (i == std::string::npos || line.compare(i, keyword.size(), keyword) != 0)
    {
        return {};
    }
    i = line.find_first_not_of(" \t", i + keyword.size());
    if (i == std::string::npos) {
        return {};
    }
    char close = '\0';
    if (line[i] == '<') {
        close = '>';
    }
    else if (line[i] == '"') {
        close = '"';
    }
    else {
        return {};
    }
    const std::size_t end = line.find(close, i + 1);
    if (end == std::string::npos) {
        return {};
    }
    return line.substr(i + 1, end - (i + 1));
}

/// @brief The `#include` targets of a file.
std::vector<std::string> includes_of(const fs::path& path)
{
    std::vector<std::string> out;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        const std::string target = include_target(line);
        if (!target.empty()) {
            out.push_back(target);
        }
    }
    return out;
}

/// @brief Returns `text` with `//` and block comments removed (newlines kept),
/// so a forbidden token in a Doxygen comment never trips the symbol scan.
std::string strip_comments(const std::string& text)
{
    std::string out;
    out.reserve(text.size());
    enum class State
    {
        code,
        line_comment,
        block_comment
    } state = State::code;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        const char next = (i + 1 < text.size()) ? text[i + 1] : '\0';
        switch (state) {
            case State::code:
                if (c == '/' && next == '/') {
                    state = State::line_comment;
                    ++i;
                }
                else if (c == '/' && next == '*') {
                    state = State::block_comment;
                    ++i;
                }
                else {
                    out += c;
                }
                break;
            case State::line_comment:
                if (c == '\n') {
                    state = State::code;
                    out += c;
                }
                break;
            case State::block_comment:
                if (c == '*' && next == '/') {
                    state = State::code;
                    ++i;
                }
                else if (c == '\n') {
                    out += c;
                }
                break;
        }
    }
    return out;
}

/// @brief Asserts none of @p forbidden_dirs appears as a substring of any
/// include target in @p files, and none of @p forbidden_symbols appears in the
/// comment-stripped source of any file.
void assert_isolated(const std::vector<fs::path>& files,
                     const std::vector<std::string_view>& forbidden_dirs,
                     const std::vector<std::string_view>& forbidden_symbols)
{
    for (const auto& file : files) {
        BOOST_REQUIRE_MESSAGE(fs::exists(file),
                              "source not found: " << file.string());
        for (const auto& target : includes_of(file)) {
            for (const std::string_view bad : forbidden_dirs) {
                BOOST_TEST(target.find(bad) == std::string::npos,
                           "forbidden include '"
                               << target << "' in " << file.filename().string()
                               << " (coupling to " << bad << ")");
            }
        }
        const std::string code = strip_comments(read_file(file));
        BOOST_REQUIRE_MESSAGE(!code.empty(),
                              "source empty/unreadable: " << file.string());
        for (const std::string_view symbol : forbidden_symbols) {
            BOOST_TEST(code.find(symbol) == std::string::npos,
                       "forbidden symbol '" << symbol << "' in "
                                            << file.filename().string());
        }
    }
}

bhttp::request<bhttp::string_body> get(const std::string& target)
{
    bhttp::request<bhttp::string_body> r {bhttp::verb::get, target, 11};
    r.set(bhttp::field::host, "short.test");
    r.prepare_payload();
    return r;
}

/// @brief Masks the per-request random 32-hex request id (not derived from
/// link/tracking state, so never an oracle) so the redirect response can be
/// compared byte-for-byte modulo that inherently-unique value.
std::string mask_request_id(std::string text)
{
    static const std::regex hex32(R"([0-9a-f]{32})");
    return std::regex_replace(text, hex32, "RID");
}

}  // namespace

BOOST_AUTO_TEST_SUITE(redirect_tracking_isolation)

// The redirect fast-path sources must not reach into the tracking, fingerprint,
// or admin layers, nor name any of their symbols (C10 extended for Task 06.0 /
// T-218). commands__80 already forbids commands/tui/transport/jobs/composition;
// this is the tracking-era dimension.
BOOST_AUTO_TEST_CASE(redirect_sources_carry_no_tracking_coupling)
{
    const fs::path root = source_root();
    if (root.empty()) {
        BOOST_TEST_MESSAGE("SOURCE_DIR not defined; skipping (run via CTest)");
        return;
    }

    const std::vector<fs::path> redirect_sources = {
        root / "src" / "http" / "handlers" / "redirect_handlers.cpp",
        root / "include" / "url_shortener" / "http" / "handlers"
            / "redirect_handlers.hpp"};

    assert_isolated(redirect_sources,
                    {"url_shortener/tracking/",
                     "url_shortener/fingerprint/",
                     "url_shortener/admin/"},
                    {"TrackingIngestService",
                     "TrackingIngestItem",
                     "BoundedTrackingQueue",
                     "FingerprintNormalizer",
                     "SuspicionAnalyzer",
                     "apply_tracking_throttle",
                     "make_fingerprint_handler",
                     "make_beacon_handler"});
}

// The public tracking handler sources must not reach into the command model,
// composition root, TUI, transports, job runtime, or admin tree, nor name any
// command-registry symbol (subtask 03: handlers include no command-layer
// header).
BOOST_AUTO_TEST_CASE(tracking_handler_sources_carry_no_command_coupling)
{
    const fs::path root = source_root();
    if (root.empty()) {
        BOOST_TEST_MESSAGE("SOURCE_DIR not defined; skipping (run via CTest)");
        return;
    }

    const std::vector<fs::path> tracking_sources = {
        root / "src" / "tracking" / "tracking_handlers.cpp",
        root / "include" / "url_shortener" / "tracking"
            / "tracking_handlers.hpp"};

    assert_isolated(tracking_sources,
                    {"url_shortener/commands/",
                     "url_shortener/composition/",
                     "url_shortener/tui/",
                     "url_shortener/transport/",
                     "url_shortener/jobs",
                     "url_shortener/admin/"},
                    {"CommandRegistry",
                     "CommandRequest",
                     "ICommandClient",
                     "ArgSpec",
                     "JobRunner",
                     "execute("});
}

// The redirect response is byte-identical whether the application router was
// built with tracking enabled (a live ingest service) or disabled (null
// service): tracking wiring never perturbs the redirect fast path (T-218).
BOOST_AUTO_TEST_CASE(redirect_response_identical_with_tracking_on_or_off)
{
    tracking::BoundedTrackingQueue queue {16};
    tracking::TrackingIngestService service {queue};
    http::Router with_tracking =
        http::RouterBuilder::buildApplicationRouter(&service);
    http::Router without_tracking =
        http::RouterBuilder::buildApplicationRouter(nullptr);
    ServerConfig config;

    // A redirect for a slug that resolves to no live link: a deterministic
    // response the handler produces without any backend seeding. The tracking
    // service is never consulted on this path.
    const auto on = with_tracking.dispatch(
        get("/no-such-slug-xyz"), config, false, std::nullopt);
    const auto off = without_tracking.dispatch(
        get("/no-such-slug-xyz"), config, false, std::nullopt);

    BOOST_TEST(on.result_int() == off.result_int());
    BOOST_TEST(mask_request_id(on.body()) == mask_request_id(off.body()));
    BOOST_TEST(std::string(on[bhttp::field::location])
               == std::string(off[bhttp::field::location]));

    // The tracking service saw nothing: the redirect path never enqueues.
    BOOST_TEST(queue.get_stats().depth == 0u);
    BOOST_TEST(service.metrics().accepted.load() == 0u);
}

BOOST_AUTO_TEST_SUITE_END()
