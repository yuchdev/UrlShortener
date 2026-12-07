#define BOOST_TEST_MODULE admin_no_listener_in_local_modes_test
#include <boost/test/unit_test.hpp>

#include <array>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

// Test type: unit (structural include/symbol guard; ADR 0004 §1 contract C5,
//   threat model T-18/T-114). Mirrors commands__79_no_http_server_in_local_modes
//   for the admin listener: the dedicated loopback AdminHttpServer is built ONLY
//   in server mode (src/main.cpp), so the local-operator entry points
//   (`cmd` / `tui` / `serve-stdio`) and the one-shot `admin-create-first-admin`
//   subcommand must never include or construct it, and must bind no socket —
//   regardless of whether `--admin-enabled` and the other admin flags are passed
//   (those flags are parsed by cli_parser, but none of these code paths reach
//   AdminHttpServer, so a flag cannot conjure a listener into them).
// Scenario: none of src/cli/cmd_dispatch.cpp, src/cli/serve_stdio_dispatch.cpp,
//   src/tui/tui_entry.cpp, src/cli/admin_create_first_admin.cpp includes
//   url_shortener/http/admin_http_server.hpp or mentions AdminHttpServer /
//   admin_http_server / a listener-or-socket symbol (comment-stripped).
// Boundaries: adding an AdminHttpServer construction or an admin_http_server.hpp
//   include to any of the four files fails here with the exact file; the planted
//   self-test proves the scan is not vacuous.
// On failure first check: did a local mode or the first-admin bootstrap start
//   constructing the admin listener? The admin acceptor lives only in server
//   mode (src/main.cpp, guarded by config.admin.enabled).

namespace fs = std::filesystem;

namespace
{

/// Symbols that would betray a translation unit constructing the admin listener
/// or any socket/acceptor. The first two are the admin-specific additions over
/// the commands__79 set; the rest are the shared listener/Asio/raw-socket tokens
/// (a local mode binds nothing, TCP or UNIX-domain). Matched textually after
/// comment stripping — every target file documents the invariant in prose.
constexpr std::array<std::string_view, 9> k_forbidden_symbols = {
    "AdminHttpServer",
    "admin_http_server",
    "io_context",
    "acceptor",
    "boost::asio",
    "socket(",
    "bind(",
    "listen(",
    "AF_UNIX",
};

/// Include targets none of the scanned files may name.
constexpr std::array<std::string_view, 2> k_forbidden_includes = {
    "url_shortener/http/admin_http_server.hpp",
    "url_shortener/http/http_server.hpp",
};

/// @brief Reads a whole file into a string; empty when it cannot be opened (a
///        missing file never produces a false guard failure).
std::string read_file(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

/// @brief Returns @p text with `//` line and `/* */` block comment bodies
///        removed, newlines preserved (so prose documenting the forbidden tokens
///        never false-positives the symbol scan).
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

/// @brief The project source root, or empty when SOURCE_DIR is undefined.
fs::path source_root()
{
#ifdef SOURCE_DIR
    return fs::path(SOURCE_DIR);
#else
    return {};
#endif
}

/// @brief The four entry-point translation units that must carry no admin
///        listener: the three local modes plus the one-shot first-admin CLI.
std::array<fs::path, 4> scanned_entries(const fs::path& root)
{
    return {root / "src" / "cli" / "cmd_dispatch.cpp",
            root / "src" / "cli" / "serve_stdio_dispatch.cpp",
            root / "src" / "tui" / "tui_entry.cpp",
            root / "src" / "cli" / "admin_create_first_admin.cpp"};
}

}  // namespace

// Scenario: none of the four entry sources includes the admin/public listener
//   header or mentions a listener/socket symbol (comment-stripped).
// Boundaries: an AdminHttpServer construction or admin_http_server.hpp include
//   in any of them fails with the file name.
BOOST_AUTO_TEST_CASE(entry_points_construct_no_admin_listener)
{
    const fs::path root = source_root();
    if (root.empty()) {
        BOOST_TEST_MESSAGE("SOURCE_DIR not defined; skipping (run via CTest)");
        return;
    }

    bool scanned_any = false;
    for (const fs::path& file : scanned_entries(root)) {
        const std::string raw = read_file(file);
        BOOST_REQUIRE_MESSAGE(!raw.empty(),
                              "entry source empty/unreadable: " << file.string());
        scanned_any = true;

        // Include scan on the raw text (includes are never in comments here).
        for (const std::string_view bad : k_forbidden_includes) {
            BOOST_TEST(raw.find(bad) == std::string::npos,
                       "forbidden include '"
                           << bad << "' in " << file.filename().string()
                           << " (C5: the admin listener lives only in server "
                              "mode, src/main.cpp)");
        }

        // Symbol scan on comment-stripped code.
        const std::string code = strip_comments(raw);
        for (const std::string_view symbol : k_forbidden_symbols) {
            BOOST_TEST(code.find(symbol) == std::string::npos,
                       "forbidden listener/socket symbol '"
                           << symbol << "' in " << file.filename().string()
                           << " (C5: this path binds no socket and builds no "
                              "AdminHttpServer, even with --admin-enabled)");
        }
    }
    BOOST_TEST(scanned_any, "no entry sources scanned; files missing?");
}

// Negative self-test: a fixture that constructs an AdminHttpServer, includes
//   admin_http_server.hpp, and also names listener tokens ONLY inside comments
//   is caught by the include/symbol scans for the live tokens while the
//   commented ones are stripped — proving the guard is not vacuous and that
//   comment stripping is load-bearing.
BOOST_AUTO_TEST_CASE(guard_flags_a_planted_admin_listener)
{
    const std::string tainted =
        "#include <url_shortener/http/admin_http_server.hpp>\n"
        "// io_context only in a line comment is ignored\n"
        "/* boost::asio only in a block comment is ignored */\n"
        "void f() { AdminHttpServer server(cfg, std::move(router)); }\n";

    // Include scan sees the raw include.
    BOOST_TEST(tainted.find("url_shortener/http/admin_http_server.hpp")
               != std::string::npos);

    // After stripping comments: the live construction token survives, while the
    // tokens that appeared ONLY inside comments are gone.
    const std::string code = strip_comments(tainted);
    BOOST_TEST(code.find("AdminHttpServer") != std::string::npos);
    BOOST_TEST(code.find("io_context") == std::string::npos);
    BOOST_TEST(code.find("boost::asio") == std::string::npos);
}
