#define BOOST_TEST_MODULE admin_static_assets_test
#include <boost/test/unit_test.hpp>

#include <filesystem>
#include <fstream>
#include <string>

#if defined(__unix__) || defined(__APPLE__)
#    include <unistd.h>
#endif

#include <boost/beast/http.hpp>

#include "url_shortener/admin/http/admin_static_assets.hpp"
#include "url_shortener/core/config.hpp"

// Test type: unit (static-asset handler + filesystem).
// Scenario: SPA serving + path-traversal hardening + security/cache headers
// (R10, R11).
// Boundaries: `..`, encoded `..`, dotfile, symlink escape, SPA fallback, method.
// On failure first check: AdminStaticAssetsHandler::serve percent-decode and
// post-canonicalisation root re-confinement.

namespace bhttp = boost::beast::http;
namespace fs = std::filesystem;
using url_shortener::admin::AdminStaticAssetsHandler;

#ifndef ADMIN_TEST_SCRATCH_DIR
#    define ADMIN_TEST_SCRATCH_DIR "."
#endif

namespace
{

struct AssetTree
{
    fs::path root;
    fs::path outside;

    AssetTree()
    {
        const fs::path base = fs::path(ADMIN_TEST_SCRATCH_DIR)
            / ("admin_assets_test_" + std::to_string(::getpid()));
        fs::remove_all(base);
        root = base / "dist";
        outside = base / "secret_outside";
        fs::create_directories(root / "assets");
        fs::create_directories(outside);
        write(root / "index.html", "<html>spa</html>");
        write(root / "assets" / "app.js", "console.log(1)");
        write(root / ".secret", "dotfile-secret");
        write(outside / "passwd", "root:x:0:0");
        // Symlink inside the root pointing outside it.
        std::error_code ec;
        fs::create_symlink(outside / "passwd", root / "assets" / "escape.js",
                           ec);
        symlink_ok = !ec;
    }

    ~AssetTree()
    {
        std::error_code ec;
        fs::remove_all(root.parent_path(), ec);
    }

    bool symlink_ok = false;

    static void write(const fs::path& p, const std::string& body)
    {
        std::ofstream out(p, std::ios::binary);
        out << body;
    }
};

bhttp::request<bhttp::string_body> get(const std::string& target)
{
    bhttp::request<bhttp::string_body> req {bhttp::verb::get, target, 11};
    req.set(bhttp::field::host, "127.0.0.1:9000");
    return req;
}

}  // namespace

BOOST_AUTO_TEST_CASE(serves_fingerprinted_asset_with_immutable_cache)
{
    AssetTree tree;
    AdminStaticAssetsHandler h(tree.root.string());
    ServerConfig config;
    const auto res = h.serve(get("/admin/assets/app.js"), config, false);
    BOOST_TEST(res.result_int() == 200);
    BOOST_TEST(res.body() == "console.log(1)");
    BOOST_TEST(res[bhttp::field::cache_control].find("immutable")
               != boost::beast::string_view::npos);
    BOOST_TEST(res["X-Content-Type-Options"] == "nosniff");
    BOOST_TEST(res["X-Frame-Options"] == "DENY");
}

BOOST_AUTO_TEST_CASE(index_has_no_cache_and_csp)
{
    AssetTree tree;
    AdminStaticAssetsHandler h(tree.root.string());
    ServerConfig config;
    const auto res = h.serve(get("/admin"), config, false);
    BOOST_TEST(res.result_int() == 200);
    BOOST_TEST(res.body() == "<html>spa</html>");
    BOOST_TEST(res[bhttp::field::cache_control] == "no-cache");
    const auto csp = res["Content-Security-Policy"];
    BOOST_TEST(csp.find("frame-ancestors 'none'")
               != boost::beast::string_view::npos);
    BOOST_TEST(csp.find("unsafe-inline") == boost::beast::string_view::npos);
}

BOOST_AUTO_TEST_CASE(spa_fallback_serves_index_for_unknown_route)
{
    AssetTree tree;
    AdminStaticAssetsHandler h(tree.root.string());
    ServerConfig config;
    const auto res = h.serve(get("/admin/dashboard/links"), config, false);
    BOOST_TEST(res.result_int() == 200);
    BOOST_TEST(res.body() == "<html>spa</html>");
}

BOOST_AUTO_TEST_CASE(rejects_dotdot_traversal)
{
    AssetTree tree;
    AdminStaticAssetsHandler h(tree.root.string());
    ServerConfig config;
    const auto res = h.serve(get("/admin/assets/../../secret_outside/passwd"),
                             config, false);
    BOOST_TEST(res.result_int() == 404);
}

BOOST_AUTO_TEST_CASE(rejects_encoded_traversal)
{
    AssetTree tree;
    AdminStaticAssetsHandler h(tree.root.string());
    ServerConfig config;
    // %2e%2e%2f == ../  — a single decode leaves "../", which is rejected as a
    // traversal segment (and any surviving % would also be rejected).
    const auto res =
        h.serve(get("/admin/assets/%2e%2e%2f%2e%2e%2fsecret_outside%2fpasswd"),
                config, false);
    BOOST_TEST(res.result_int() == 404);
}

BOOST_AUTO_TEST_CASE(rejects_dotfile)
{
    AssetTree tree;
    AdminStaticAssetsHandler h(tree.root.string());
    ServerConfig config;
    const auto res = h.serve(get("/admin/.secret"), config, false);
    BOOST_TEST(res.result_int() == 404);
}

BOOST_AUTO_TEST_CASE(rejects_symlink_escape)
{
    AssetTree tree;
    if (!tree.symlink_ok) {
        return;  // platform without symlink support; nothing to assert.
    }
    AdminStaticAssetsHandler h(tree.root.string());
    ServerConfig config;
    const auto res = h.serve(get("/admin/assets/escape.js"), config, false);
    BOOST_TEST(res.result_int() == 404);
}

BOOST_AUTO_TEST_CASE(assets_miss_is_hard_404_not_spa_fallback)
{
    AssetTree tree;
    AdminStaticAssetsHandler h(tree.root.string());
    ServerConfig config;
    const auto res = h.serve(get("/admin/assets/missing.js"), config, false);
    BOOST_TEST(res.result_int() == 404);
}

BOOST_AUTO_TEST_CASE(non_get_head_is_405)
{
    AssetTree tree;
    AdminStaticAssetsHandler h(tree.root.string());
    ServerConfig config;
    bhttp::request<bhttp::string_body> req {bhttp::verb::post, "/admin", 11};
    req.set(bhttp::field::host, "127.0.0.1:9000");
    const auto res = h.serve(req, config, false);
    BOOST_TEST(res.result_int() == 405);
}

BOOST_AUTO_TEST_CASE(head_returns_headers_with_empty_body)
{
    AssetTree tree;
    AdminStaticAssetsHandler h(tree.root.string());
    ServerConfig config;
    bhttp::request<bhttp::string_body> req {bhttp::verb::head,
                                            "/admin/assets/app.js", 11};
    req.set(bhttp::field::host, "127.0.0.1:9000");
    const auto res = h.serve(req, config, false);
    BOOST_TEST(res.result_int() == 200);
    BOOST_TEST(res.body().empty());
    // Content-Length still reflects the full asset size.
    BOOST_TEST(res[bhttp::field::content_length] == "14");
    BOOST_TEST(res["X-Content-Type-Options"] == "nosniff");
}

BOOST_AUTO_TEST_CASE(not_found_carries_security_headers)
{
    AssetTree tree;
    AdminStaticAssetsHandler h(tree.root.string());
    ServerConfig config;
    const auto res = h.serve(get("/admin/assets/missing.js"), config, false);
    BOOST_TEST(res.result_int() == 404);
    BOOST_TEST(res["X-Content-Type-Options"] == "nosniff");
    BOOST_TEST(res["X-Frame-Options"] == "DENY");
    BOOST_TEST(res["Referrer-Policy"] == "no-referrer");
}
