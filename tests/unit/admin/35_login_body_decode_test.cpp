#define BOOST_TEST_MODULE login_body_decode_test
#include <boost/test/unit_test.hpp>

#include <optional>
#include <string>
#include <vector>

#include "url_shortener/admin/http/admin_auth_endpoints.hpp"
#include "url_shortener/commands/arg_spec.hpp"
#include "url_shortener/commands/json_scan.hpp"
#include "url_shortener/storage/admin_audit_sanitize.hpp"

// Test type: unit (admin login body decoding; Task 07.0 subtask 05, Defect 1).
// Scenario: the admin login endpoint must decode `{username,password}` byte for
//   byte the way the command layer decodes string arguments
//   (commands::ArgsView::get_string -> decode_json_string), so a credential
//   that user.create / user.reset_password / admin-create-first-admin accept can
//   log in. The previous extractJsonStringField path left JSON escapes undecoded
//   and could never match the stored hash.
// Boundaries: every JSON escape class - tab, newline, U+0001, an escape of an
//   ordinary char (\u0041 == 'A'), quote, backslash, a non-ASCII \uXXXX, and a
//   surrogate pair; a duplicate top-level key; a hostile escaped username whose
//   decoded control bytes must sanitise to bounded text for the audit trail.
// On failure first check: admin::decodeLoginStringField in
//   admin_auth_endpoints.cpp and commands::decode_json_string in json_scan.cpp.

using url_shortener::admin::decodeLoginStringField;
using url_shortener::commands::ArgSpec;
using url_shortener::commands::ArgsView;
using url_shortener::commands::ArgType;
using url_shortener::commands::CommandError;
using url_shortener::commands::decode_json_string;
using url_shortener::commands::validate_args;
using url_shortener::storage::AdminAuditRecord;
using url_shortener::storage::sanitizeAuditRecord;

namespace
{

/// Decodes the password field through the actual command-layer path: validate a
/// `{password: ...}` args object with a string spec, then read it back via
/// ArgsView::get_string (which is decode_json_string(member.raw)).
std::optional<std::string> commandLayerPassword(const std::string& args_json)
{
    ArgSpec password;
    password.name = "password";
    password.type = ArgType::string;
    password.required = true;
    password.secret = true;
    password.max_length = 1024;

    ArgsView view;
    CommandError error;
    if (!validate_args({password}, args_json, &view, &error)) {
        return std::nullopt;
    }
    return view.get_string("password");
}

/// Builds a login body with the given raw (already JSON-escaped) token bytes as
/// the password value, so the test controls the exact on-the-wire JSON.
std::string loginBody(const std::string& escaped_password)
{
    return "{\"username\":\"u\",\"password\":\"" + escaped_password + "\"}";
}

}  // namespace

// Every escape class decodes identically in the login endpoint and the command
// layer, and to the expected literal bytes. This is the core invariant: a
// password user.create accepts logs in byte for byte.
BOOST_AUTO_TEST_CASE(login_password_decodes_like_command_layer)
{
    struct Case
    {
        const char* name;
        std::string escaped;   // the bytes between the JSON quotes
        std::string expected;  // the decoded plaintext
    };
    const std::vector<Case> cases = {
        {"tab", "\\t", std::string("\t")},
        {"newline", "\\n", std::string("\n")},
        {"u0001", "\\u0001", std::string(1, '\x01')},
        {"escape_of_ordinary", "\\u0041", std::string("A")},
        {"quote", "\\\"", std::string("\"")},
        {"backslash", "\\\\", std::string("\\")},
        // \u00e9 (LATIN SMALL LETTER E WITH ACUTE) -> UTF-8 C3 A9.
        {"non_ascii_escape", "\\u00e9", std::string("\xC3\xA9")},
        // Raw (already UTF-8) non-ASCII bytes pass through unchanged.
        {"non_ascii_raw", std::string("\xC3\xA9"), std::string("\xC3\xA9")},
        // Surrogate pair for U+1F600 (GRINNING FACE) -> UTF-8 F0 9F 98 80.
        {"surrogate_pair", "\\ud83d\\ude00",
         std::string("\xF0\x9F\x98\x80")}};

    for (const Case& c : cases) {
        const std::string body = loginBody(c.escaped);
        const std::optional<std::string> login =
            decodeLoginStringField(body, "password");
        const std::optional<std::string> command =
            commandLayerPassword("{\"password\":\"" + c.escaped + "\"}");

        BOOST_TEST_REQUIRE(login.has_value(), c.name);
        BOOST_TEST_REQUIRE(command.has_value(), c.name);
        BOOST_TEST(*login == c.expected, c.name);
        // Byte-for-byte identical to what the command layer (and thus
        // user.create) would store/verify.
        BOOST_TEST(*login == *command, c.name);
    }
}

// Missing / wrong-typed members and a duplicate top-level key all yield
// std::nullopt (the login endpoint maps that to a generic 401).
BOOST_AUTO_TEST_CASE(login_decode_rejects_missing_wrong_type_and_duplicates)
{
    BOOST_TEST(!decodeLoginStringField("{\"username\":\"u\"}", "password"));
    // password is a number, not a string.
    BOOST_TEST(!decodeLoginStringField("{\"password\":12}", "password"));
    // Duplicate top-level key is rejected by scan_object.
    BOOST_TEST(!decodeLoginStringField(
        "{\"password\":\"a\",\"password\":\"b\"}", "password"));
    // Not a JSON object at all.
    BOOST_TEST(!decodeLoginStringField("\"just a string\"", "password"));
    // Invalid escape -> undecodable.
    BOOST_TEST(!decodeLoginStringField("{\"password\":\"\\x\"}", "password"));
}

// A hostile escaped username (`a\u0000c\nd`) decodes to bytes a NUL c LF d; once
// stored it must become sanitised/bounded text (`acd`), never the raw escape
// text `au0000cnd` the old extractJsonStringField path produced.
BOOST_AUTO_TEST_CASE(hostile_username_decodes_then_sanitises_to_bounded_text)
{
    const std::string body =
        "{\"username\":\"a\\u0000c\\nd\",\"password\":\"irrelevant123\"}";
    const std::optional<std::string> username =
        decodeLoginStringField(body, "username");
    BOOST_TEST_REQUIRE(username.has_value());

    // The decoded form carries the embedded NUL and the newline verbatim; the
    // login endpoint passes this through to AdminAuthService so it is audited
    // (the stored row is sanitised, not the raw escape text).
    const std::string expected_decoded = std::string("a\0c\nd", 5);
    BOOST_TEST(*username == expected_decoded);

    AdminAuditRecord row;
    row.console_user = *username;
    const AdminAuditRecord sanitised = sanitizeAuditRecord(row);
    BOOST_TEST(sanitised.console_user == "acd");
    // Regression guard: never the old literal-escape mangling.
    BOOST_TEST(sanitised.console_user != "au0000cnd");
}
