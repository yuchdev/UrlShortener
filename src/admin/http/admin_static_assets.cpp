#include "url_shortener/admin/http/admin_static_assets.hpp"

#include <cctype>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string_view>
#include <vector>

#include "url_shortener/core/http_status.hpp"
#include "url_shortener/http/request_handlers.hpp"

namespace url_shortener::admin
{

namespace fs = std::filesystem;
namespace bhttp = boost::beast::http;

namespace
{

/**
 * @brief Percent-decodes a path exactly once.
 *
 * Single-pass decode only: the caller then refuses any surviving `%` so a
 * double-encoded traversal (`%252e`) cannot be re-decoded into `..`
 * (threat model T-138). Writes the decoded string to @p out.
 * @param in The raw (still-encoded) sub-path.
 * @param[out] out Receives the decoded bytes.
 * @return `false` on a malformed `%XX` escape (non-hex or truncated); `true`
 * otherwise.
 */
bool percent_decode_once(std::string_view in, std::string* out)
{
    out->clear();
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] != '%') {
            out->push_back(in[i]);
            continue;
        }
        if (i + 2 >= in.size()) {
            return false;
        }
        const auto hex = [](char c) -> int {
            if (c >= '0' && c <= '9') {
                return c - '0';
            }
            if (c >= 'a' && c <= 'f') {
                return c - 'a' + 10;
            }
            if (c >= 'A' && c <= 'F') {
                return c - 'A' + 10;
            }
            return -1;
        };
        const int hi = hex(in[i + 1]);
        const int lo = hex(in[i + 2]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out->push_back(static_cast<char>((hi << 4) | lo));
        i += 2;
    }
    return true;
}

/**
 * @brief Maps a filename extension to a fixed, never-sniffed content type.
 * @param path The resolved file path.
 * @return The allowlisted content type, or `application/octet-stream` for an
 * unknown extension.
 */
std::string content_type_for(const fs::path& path)
{
    const std::string ext = path.extension().string();
    if (ext == ".html") {
        return "text/html; charset=utf-8";
    }
    if (ext == ".js" || ext == ".mjs") {
        return "text/javascript; charset=utf-8";
    }
    if (ext == ".css") {
        return "text/css; charset=utf-8";
    }
    if (ext == ".json" || ext == ".map") {
        return "application/json";
    }
    if (ext == ".svg") {
        return "image/svg+xml";
    }
    if (ext == ".png") {
        return "image/png";
    }
    if (ext == ".jpg" || ext == ".jpeg") {
        return "image/jpeg";
    }
    if (ext == ".ico") {
        return "image/x-icon";
    }
    if (ext == ".webp") {
        return "image/webp";
    }
    if (ext == ".woff2") {
        return "font/woff2";
    }
    if (ext == ".woff") {
        return "font/woff";
    }
    if (ext == ".txt") {
        return "text/plain; charset=utf-8";
    }
    return "application/octet-stream";
}

/**
 * @brief Applies the SPA security headers to a response (T-139/R11).
 *
 * `nosniff`, `Referrer-Policy: no-referrer`, and `X-Frame-Options: DENY` on
 * every static response; a restrictive CSP (no `unsafe-inline`,
 * `frame-ancestors 'none'`) additionally on HTML responses.
 * @param[in,out] res The response to decorate.
 * @param is_html `true` for `index.html`/the SPA fallback.
 */
void apply_security_headers(http::BeastResponse& res, bool is_html)
{
    res.set("X-Content-Type-Options", "nosniff");
    res.set("Referrer-Policy", "no-referrer");
    res.set("X-Frame-Options", "DENY");
    if (is_html) {
        res.set("Content-Security-Policy",
                "default-src 'self'; script-src 'self'; style-src 'self'; "
                "connect-src 'self'; img-src 'self' data:; font-src 'self'; "
                "object-src 'none'; base-uri 'none'; frame-ancestors 'none'");
    }
}

}  // namespace

AdminStaticAssetsHandler::AdminStaticAssetsHandler(std::string assets_dir)
    : _assets_dir(std::move(assets_dir))
{
}

http::BeastResponse AdminStaticAssetsHandler::serve(const http::BeastRequest& req,
                                                    const ServerConfig& config,
                                                    bool is_tls) const
{
    if (req.method() != bhttp::verb::get && req.method() != bhttp::verb::head) {
        http::BeastResponse res = url_shortener::makeApiErrorResponse(req,
                                                                      config,
                                                                      is_tls,
                                                                      toUnsigned(bhttp::status::method_not_allowed),
                                                                      "invalid_method",
                                                                      "Only GET and HEAD are supported");
        res.set(bhttp::field::allow, "GET, HEAD");
        apply_security_headers(res, /*is_html=*/false);
        return res;
    }

    // Derive the sub-path below "/admin" and strip any query string.
    std::string_view target(req.target().data(), req.target().size());
    const std::size_t q = target.find('?');
    if (q != std::string_view::npos) {
        target = target.substr(0, q);
    }
    std::string_view sub = target;
    static constexpr std::string_view k_prefix = "/admin";
    if (sub.substr(0, k_prefix.size()) == k_prefix) {
        sub.remove_prefix(k_prefix.size());
    }
    while (!sub.empty() && sub.front() == '/') {
        sub.remove_prefix(1);
    }

    const auto not_found = [&]() {
        http::BeastResponse res = url_shortener::makeApiErrorResponse(
            req, config, is_tls, toUnsigned(bhttp::status::not_found), "not_found", "Not found");
        // A refusal still carries the base security headers (T-139/R11): a 404
        // body must not be MIME-sniffed or framed.
        apply_security_headers(res, /*is_html=*/false);
        return res;
    };

    // Single percent-decode, then refuse any surviving '%' (no double-decode).
    std::string decoded;
    if (!percent_decode_once(sub, &decoded)) {
        return not_found();
    }
    if (decoded.find('%') != std::string::npos || decoded.find('\0') != std::string::npos
        || decoded.find('\\') != std::string::npos) {
        return not_found();
    }

    // Reject traversal and dotfile components explicitly, before resolution.
    bool is_spa_fallback = decoded.empty();
    {
        std::vector<std::string> segments;
        std::string current;
        for (char c : decoded) {
            if (c == '/') {
                if (!current.empty()) {
                    segments.push_back(current);
                    current.clear();
                }
            }
            else {
                current.push_back(c);
            }
        }
        if (!current.empty()) {
            segments.push_back(current);
        }
        for (const std::string& seg : segments) {
            if (seg == ".." || (!seg.empty() && seg.front() == '.')) {
                return not_found();  // traversal or dotfile
            }
        }
    }

    const bool under_assets = decoded.rfind("assets/", 0) == 0;

    std::error_code ec;
    const fs::path root = fs::weakly_canonical(fs::path(_assets_dir), ec);
    if (ec) {
        return not_found();
    }

    fs::path candidate = is_spa_fallback ? root : fs::weakly_canonical(root / decoded, ec);
    if (ec) {
        return not_found();
    }

    // History fallback: a non-asset, non-existent path serves index.html so the
    // SPA router can handle the route. An /assets/* miss is a hard 404.
    bool serve_index = is_spa_fallback;
    if (!is_spa_fallback) {
        // Re-confine AFTER canonicalisation (defeats in-root symlink escape /
        // TOCTOU, threat model T-138). Compare path prefixes component-wise.
        const std::string root_s = root.string();
        const std::string cand_s = candidate.string();
        const bool inside = cand_s.size() >= root_s.size() && cand_s.compare(0, root_s.size(), root_s) == 0
            && (cand_s.size() == root_s.size() || cand_s[root_s.size()] == fs::path::preferred_separator);
        if (!inside) {
            return not_found();
        }
        if (!fs::is_regular_file(candidate, ec) || ec) {
            if (under_assets) {
                return not_found();
            }
            serve_index = true;
        }
    }

    if (serve_index) {
        candidate = root / "index.html";
    }

    std::ifstream in(candidate, std::ios::binary);
    if (!in) {
        return not_found();
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string body = ss.str();

    const std::string ctype = content_type_for(candidate);
    const bool is_html = ctype.rfind("text/html", 0) == 0;

    http::BeastResponse res =
        url_shortener::makeResponse(req, config, is_tls, toUnsigned(bhttp::status::ok), body, ctype);
    apply_security_headers(res, is_html);
    // Fingerprinted bundles are immutable; index.html / SPA fallback must be
    // revalidated so a deploy is picked up.
    if (under_assets && !serve_index) {
        res.set(bhttp::field::cache_control, "public, max-age=31536000, immutable");
    }
    else {
        res.set(bhttp::field::cache_control, "no-cache");
    }
    // HEAD: return the headers (including the correct Content-Length) with an
    // empty body (RFC 9110). makeResponse already set Content-Length from the
    // full body; keep it and clear the payload.
    if (req.method() == bhttp::verb::head) {
        res.content_length(body.size());
        res.body().clear();
    }
    return res;
}

}  // namespace url_shortener::admin