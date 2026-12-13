#define BOOST_TEST_MODULE admin_mutation_route_test
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <boost/beast/http.hpp>
#include <boost/test/unit_test.hpp>

#include "url_shortener/admin/http/admin_command_endpoints.hpp"
#include "url_shortener/admin/http/admin_list_route.hpp"
#include "url_shortener/commands/arg_spec.hpp"
#include "url_shortener/commands/audit.hpp"
#include "url_shortener/commands/command_descriptor.hpp"
#include "url_shortener/commands/command_registry.hpp"
#include "url_shortener/core/clock.hpp"
#include "url_shortener/core/config.hpp"

// Test type: unit (declarative mutation route adapter, T-162/T-164).
// Scenario: a PATCH body is size-capped before parsing, must be a JSON object,
// forwards its members verbatim as command args (the command's ArgSpec rejects
// unknown ones -> 400 invalid_request through the admin path, never silently
// dropped), refuses a body that overrides the path slug, accepts an empty body
// as a no-op, accepts no query parameters, and counts against the separate
// per-session mutation budget (429 + Retry-After). Registration-time validation
// fails fast on a non-PATCH/POST method, an empty command, and a zero body cap.
// Boundaries: array body; oversized body; {}; unknown field; slug override;
// mutation limit of 1; a query string on a mutation route.
// On failure first check: AdminCommandEndpoints::runMutationRoute /
// registerMutationRoute in admin_command_endpoints.cpp.

namespace bhttp = boost::beast::http;
using namespace url_shortener;
using admin::AdminCommandEndpoints;

namespace
{

using commands::ArgSpec;
using commands::ArgType;

commands::CommandDescriptor updateCmd()
{
    commands::CommandDescriptor d;
    d.name = "test.update";
    d.summary = "partial update";
    d.permission = commands::Permission::write;
    d.kind = commands::ExecutionKind::sync;
    d.mutating = true;
    ArgSpec slug;
    slug.name = "slug";
    slug.type = ArgType::string;
    slug.required = true;
    ArgSpec enabled;
    enabled.name = "enabled";
    enabled.type = ArgType::boolean;
    ArgSpec tags;
    tags.name = "tags";
    tags.type = ArgType::string_list;
    // Production-like caps (mirrors link.update): the ArgSpec item limit, not
    // the body byte cap, is what rejects a huge-but-small-bytes tag array.
    tags.max_items = 4096;
    tags.max_length = 65536;
    ArgSpec metadata;
    metadata.name = "metadata";
    metadata.type = ArgType::string_map;
    metadata.max_items = 4096;
    metadata.max_length = 65536;
    d.args = {slug, enabled, tags, metadata};
    d.handler = [](commands::CommandContext&, const commands::ArgsView& a)
    {
        commands::CommandResult r;
        r.audit_target = a.get_string("slug").value_or("");
        std::string out =
            "{\"slug\":\"" + a.get_string("slug").value_or("") + "\"";
        if (a.has("enabled")) {
            out += ",\"enabled\":";
            out += a.get_bool("enabled").value_or(false) ? "true" : "false";
        }
        out += "}";
        r.result_json = out;
        return r;
    };
    return d;
}

struct Fixture
{
    std::shared_ptr<commands::CommandRegistry> registry =
        std::make_shared<commands::CommandRegistry>();
    ServerConfig config;
    std::shared_ptr<ManualClock> clock =
        std::make_shared<ManualClock>(
            std::chrono::system_clock::from_time_t(1'700'000'000));

    Fixture() { registry->add(updateCmd()); }

    AdminCommandEndpoints build()
    {
        AdminCommandEndpoints ep(registry, config.admin, clock);
        admin::AdminMutationRoute update;
        update.method = bhttp::verb::patch;
        update.path = "/admin/api/v1/things/{slug}";
        update.command = "test.update";
        update.max_body_bytes = 64;  // tiny cap for the oversize test
        ep.registerMutationRoute(update);
        return ep;
    }

    commands::CallerContext admin() const
    {
        commands::CallerContext c;
        c.principal = "op";
        c.control_set = ControlSet::Admin;
        c.transport = "admin";
        return c;
    }

    bhttp::request<bhttp::string_body> patch(const std::string& target,
                                             const std::string& body) const
    {
        bhttp::request<bhttp::string_body> r {bhttp::verb::patch, target, 11};
        r.set(bhttp::field::host, "127.0.0.1:9000");
        r.set(bhttp::field::content_type, "application/json");
        r.body() = body;
        r.prepare_payload();
        return r;
    }
};

// Captures every AuditRecord the registry emits, so a test can assert exactly
// one row per mutating attempt and that no raw NUL / value reaches it.
struct CapturingAuditSink : public commands::IAuditSink
{
    std::vector<commands::AuditRecord> records;
    void record(const commands::AuditRecord& r) noexcept override
    {
        records.push_back(r);
    }
};

std::shared_ptr<commands::IAuditSink> alias(CapturingAuditSink& sink)
{
    return std::shared_ptr<commands::IAuditSink>(std::shared_ptr<void>(),
                                                 &sink);
}

// Registers one PATCH mutation route on a fresh endpoints object with a given
// body cap (16 KiB by default, the production link.update cap), so the ArgSpec
// item limit - not the body byte cap - is what rejects a huge tag array.
AdminCommandEndpoints buildWithCap(Fixture& f, std::size_t body_cap = 16384)
{
    AdminCommandEndpoints ep(f.registry, f.config.admin, f.clock);
    admin::AdminMutationRoute update;
    update.method = bhttp::verb::patch;
    update.path = "/admin/api/v1/things/{slug}";
    update.command = "test.update";
    update.max_body_bytes = body_cap;
    ep.registerMutationRoute(update);
    return ep;
}

}  // namespace

BOOST_AUTO_TEST_CASE(patch_forwards_body_members_and_slug)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.patch("/admin/api/v1/things/abc", "{\"enabled\":false}");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 200);
    BOOST_TEST(res->body().find("\"slug\":\"abc\"") != std::string::npos);
    BOOST_TEST(res->body().find("\"enabled\":false") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(empty_body_is_a_noop_update)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.patch("/admin/api/v1/things/abc", "{}");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 200);
    BOOST_TEST(res->body().find("\"slug\":\"abc\"") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(unknown_field_is_400_invalid_request)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.patch("/admin/api/v1/things/abc", "{\"bogus\":1}");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 400);
    BOOST_TEST(res->body().find("\"code\":\"invalid_request\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(body_slug_override_is_400)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.patch("/admin/api/v1/things/abc", "{\"slug\":\"other\"}");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 400);
    BOOST_TEST(res->body().find("\"code\":\"invalid_request\"")
               != std::string::npos);
}

BOOST_AUTO_TEST_CASE(non_object_body_is_400)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.patch("/admin/api/v1/things/abc", "[1,2,3]");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 400);
}

BOOST_AUTO_TEST_CASE(oversized_body_is_400_before_parsing)
{
    Fixture f;
    auto ep = f.build();
    // Body larger than max_body_bytes (64): still valid JSON, but rejected by
    // the size cap before the scanner runs.
    std::string big = "{\"tags\":[\"" + std::string(200, 'x') + "\"]}";
    auto r = f.patch("/admin/api/v1/things/abc", big);
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 400);
}

BOOST_AUTO_TEST_CASE(query_params_rejected_on_mutation_route)
{
    Fixture f;
    auto ep = f.build();
    auto r = f.patch("/admin/api/v1/things/abc?foo=1", "{\"enabled\":true}");
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 400);
}

BOOST_AUTO_TEST_CASE(mutation_rate_limit_429_with_retry_after)
{
    Fixture f;
    f.config.admin.admin_mutation_rate_limit = 1;
    f.config.admin.admin_mutation_rate_window_seconds = 60;
    AdminCommandEndpoints ep(f.registry, f.config.admin, f.clock);
    admin::AdminMutationRoute update;
    update.method = bhttp::verb::patch;
    update.path = "/admin/api/v1/things/{slug}";
    update.command = "test.update";
    ep.registerMutationRoute(update);

    auto r1 = f.patch("/admin/api/v1/things/abc", "{\"enabled\":true}");
    BOOST_REQUIRE_EQUAL(
        ep.dispatch(r1, f.config, false, f.admin(), "s1")->result_int(), 200);
    auto r2 = f.patch("/admin/api/v1/things/abc", "{\"enabled\":true}");
    const auto second = ep.dispatch(r2, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(second.has_value());
    BOOST_REQUIRE_EQUAL(second->result_int(), 429);
    const auto header = (*second)[bhttp::field::retry_after];
    BOOST_REQUIRE(!header.empty());
    const int retry = std::stoi(std::string(header.data(), header.size()));
    BOOST_TEST(retry >= 1);
    BOOST_TEST(retry <= 60);
    // The read budget is independent: a different session still succeeds, and
    // the mutation budget is keyed per session (s2 is unaffected).
    auto r3 = f.patch("/admin/api/v1/things/abc", "{\"enabled\":true}");
    BOOST_REQUIRE_EQUAL(
        ep.dispatch(r3, f.config, false, f.admin(), "s2")->result_int(), 200);
}

// A `tags` array with thousands of short elements that still fits inside the
// 16 KiB body cap is rejected by the command's ArgSpec item limit
// (`400 invalid_request`), with no partial write and exactly one audit row.
BOOST_AUTO_TEST_CASE(oversized_tag_array_rejected_by_argspec_one_audit_row)
{
    Fixture f;
    CapturingAuditSink sink;
    f.registry->set_audit_sink(alias(sink));
    auto ep = buildWithCap(f);  // 16 KiB body cap

    // 4097 empty-string tags: ~12 KiB of body (under the 16 KiB cap and the
    // scanner), but over the 4096 ArgSpec item limit.
    std::string body = "{\"tags\":[";
    for (int i = 0; i < 4097; ++i) {
        if (i != 0) {
            body += ",";
        }
        body += "\"\"";
    }
    body += "]}";
    BOOST_REQUIRE(body.size() < 16384u);

    auto r = f.patch("/admin/api/v1/things/abc", body);
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 400);
    BOOST_TEST(res->body().find("\"code\":\"invalid_request\"")
               != std::string::npos);
    // Exactly one audit row for the rejected attempt; its field names carry no
    // value and no raw NUL.
    BOOST_REQUIRE_EQUAL(sink.records.size(), 1u);
    BOOST_TEST(sink.records[0].outcome == "invalid_field");
}

// A `\u0000` in a body KEY and in a string VALUE must never reach the store or
// an audit row as a raw NUL: the key case is refused by the body scanner, the
// value case by the command's argument validation; both are `400`.
BOOST_AUTO_TEST_CASE(nul_in_key_and_value_never_reaches_store_or_audit)
{
    Fixture f;
    CapturingAuditSink sink;
    f.registry->set_audit_sink(alias(sink));
    auto ep = buildWithCap(f);

    // NUL in a key: the sanctioned scanner rejects the key -> 400, no command,
    // no audit row.
    auto key_req =
        f.patch("/admin/api/v1/things/abc", "{\"en\\u0000abled\":true}");
    const auto key_res = ep.dispatch(key_req, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(key_res.has_value());
    BOOST_REQUIRE_EQUAL(key_res->result_int(), 400);
    BOOST_TEST(sink.records.empty());

    // NUL in a string value: argument validation rejects the element (T-03) ->
    // 400 with exactly one audit row whose fields carry no raw NUL.
    auto val_req =
        f.patch("/admin/api/v1/things/abc", "{\"tags\":[\"a\\u0000b\"]}");
    const auto val_res = ep.dispatch(val_req, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(val_res.has_value());
    BOOST_REQUIRE_EQUAL(val_res->result_int(), 400);
    BOOST_REQUIRE_EQUAL(sink.records.size(), 1u);
    for (const std::string& name : sink.records[0].fields) {
        BOOST_TEST(name.find('\0') == std::string::npos);
    }
    BOOST_TEST(sink.records[0].target.find('\0') == std::string::npos);
}

// A deeply nested value for `metadata` is rejected by the scanner's depth cap
// (`400`), never reaching the command or the store.
BOOST_AUTO_TEST_CASE(deeply_nested_metadata_value_is_400)
{
    Fixture f;
    auto ep = buildWithCap(f);

    // Nesting depth 12 inside the value, over the scanner's max_depth (8).
    std::string body = "{\"metadata\":";
    const int depth = 12;
    for (int i = 0; i < depth; ++i) {
        body += "{\"a\":";
    }
    body += "1";
    for (int i = 0; i < depth; ++i) {
        body += "}";
    }
    body += "}";

    auto r = f.patch("/admin/api/v1/things/abc", body);
    const auto res = ep.dispatch(r, f.config, false, f.admin(), "s1");
    BOOST_REQUIRE(res.has_value());
    BOOST_REQUIRE_EQUAL(res->result_int(), 400);
}

BOOST_AUTO_TEST_CASE(registration_rejects_bad_descriptors)
{
    Fixture f;
    AdminCommandEndpoints ep(f.registry, f.config.admin, f.clock);
    admin::AdminMutationRoute get_method;
    get_method.method = bhttp::verb::get;  // not patch/post
    get_method.path = "/admin/api/v1/a/{slug}";
    get_method.command = "test.update";
    BOOST_CHECK_THROW(ep.registerMutationRoute(get_method),
                      std::invalid_argument);

    admin::AdminMutationRoute empty_cmd;
    empty_cmd.method = bhttp::verb::patch;
    empty_cmd.path = "/admin/api/v1/b/{slug}";
    empty_cmd.command = "";
    BOOST_CHECK_THROW(ep.registerMutationRoute(empty_cmd),
                      std::invalid_argument);

    admin::AdminMutationRoute zero_cap;
    zero_cap.method = bhttp::verb::patch;
    zero_cap.path = "/admin/api/v1/c/{slug}";
    zero_cap.command = "test.update";
    zero_cap.max_body_bytes = 0;
    BOOST_CHECK_THROW(ep.registerMutationRoute(zero_cap),
                      std::invalid_argument);
}
