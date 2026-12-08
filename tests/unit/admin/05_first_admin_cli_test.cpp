#define BOOST_TEST_MODULE admin_first_admin_cli_test
#include <filesystem>
#include <iostream>
#include <random>
#include <sstream>
#include <string>

#include <boost/test/unit_test.hpp>

#include "url_shortener/cli/admin_create_first_admin.hpp"
#include "url_shortener/core/config.hpp"

// Test type: unit (one-shot CLI, threat model R17/T-145).
// Scenario: the first-admin bootstrap reads the password from stdin (never
//   argv), creates exactly one admin, refuses a second with a generic message,
//   rejects empty/short passwords, and never prints the password.
// Boundaries: empty password, short password, already-exists, missing data dir.
// On failure first check: read_password_from_stdin + validation in
//   admin_create_first_admin.cpp.

using url_shortener::cli::AdminCreateFirstAdminOptions;
using url_shortener::cli::RunAdminCreateFirstAdmin;

namespace
{

/// Captures stdout/stderr and feeds stdin from @p stdin_data while running the
/// one-shot; restores the streams afterward.
struct RunResult
{
    int code = -1;
    std::string out;
    std::string err;
};

std::string unique_data_dir()
{
    std::random_device device;
    const auto draw = (static_cast<unsigned long long>(device()) << 32U)
        ^ static_cast<unsigned long long>(device());
    char buffer[48];
    std::snprintf(buffer, sizeof(buffer), "us_admin_cli_%llx", draw);
    return (std::filesystem::temp_directory_path() / buffer).string();
}

RunResult run(const std::string& username,
              const std::string& stdin_data,
              const std::string& data_dir)
{
    ServerConfig config;
    config.admin.data_dir = data_dir;
    AdminCreateFirstAdminOptions options;
    options.username = username;

    std::istringstream in(stdin_data);
    std::ostringstream out;
    std::ostringstream err;
    std::streambuf* old_in = std::cin.rdbuf(in.rdbuf());
    std::streambuf* old_out = std::cout.rdbuf(out.rdbuf());
    std::streambuf* old_err = std::cerr.rdbuf(err.rdbuf());

    RunResult result;
    result.code = RunAdminCreateFirstAdmin(options, config);

    std::cin.rdbuf(old_in);
    std::cout.rdbuf(old_out);
    std::cerr.rdbuf(old_err);
    result.out = out.str();
    result.err = err.str();
    return result;
}

struct TempDir
{
    std::string path = unique_data_dir();
    ~TempDir()
    {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

}  // namespace

BOOST_AUTO_TEST_CASE(creates_first_admin_from_stdin_password)
{
    TempDir dir;
    const RunResult result = run("admin1", "sup3r-secret\n", dir.path);
    BOOST_TEST(result.code == 0);
    // The password never appears in any output.
    BOOST_TEST(result.out.find("sup3r-secret") == std::string::npos);
    BOOST_TEST(result.err.find("sup3r-secret") == std::string::npos);
    BOOST_TEST(result.out.find("admin1") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(second_invocation_fails_generic_already_exists)
{
    TempDir dir;
    BOOST_TEST(run("admin1", "sup3r-secret\n", dir.path).code == 0);
    const RunResult second = run("admin2", "another-secret\n", dir.path);
    BOOST_TEST(second.code == 3);
    BOOST_TEST(second.err.find("already") != std::string::npos);
    BOOST_TEST(second.out.find("another-secret") == std::string::npos);
    BOOST_TEST(second.err.find("another-secret") == std::string::npos);
}

BOOST_AUTO_TEST_CASE(empty_password_is_rejected)
{
    TempDir dir;
    const RunResult result = run("admin1", "\n", dir.path);
    BOOST_TEST(result.code == 2);
}

BOOST_AUTO_TEST_CASE(whitespace_only_password_is_rejected)
{
    TempDir dir;
    const RunResult result = run("admin1", "        \n", dir.path);
    BOOST_TEST(result.code == 2);
}

BOOST_AUTO_TEST_CASE(short_password_is_rejected)
{
    TempDir dir;
    const RunResult result = run("admin1", "short\n", dir.path);
    BOOST_TEST(result.code == 2);
    const bool explains_length =
        result.err.find("at least") != std::string::npos;
    BOOST_TEST(explains_length);
}

BOOST_AUTO_TEST_CASE(missing_data_dir_fails_fast)
{
    const RunResult result = run("admin1", "sup3r-secret\n", "");
    BOOST_TEST(result.code == 4);
}

BOOST_AUTO_TEST_CASE(crlf_password_is_accepted_and_cr_stripped)
{
    TempDir dir;
    // A CRLF-piped password must create the admin (the trailing \r is stripped
    // so it hashes as "sup3r-secret", not "sup3r-secret\r"; review #5).
    const RunResult result = run("admin1", "sup3r-secret\r\n", dir.path);
    BOOST_TEST(result.code == 0);
}

BOOST_AUTO_TEST_CASE(nul_in_password_is_rejected)
{
    TempDir dir;
    const std::string with_nul("sup3r\0secret\n", 13);
    const RunResult result = run("admin1", with_nul, dir.path);
    BOOST_TEST(result.code == 2);
}

BOOST_AUTO_TEST_CASE(over_long_password_is_rejected)
{
    TempDir dir;
    std::string huge(2000, 'x');
    huge.push_back('\n');
    const RunResult result = run("admin1", huge, dir.path);
    BOOST_TEST(result.code == 2);
}

BOOST_AUTO_TEST_CASE(bad_username_is_rejected)
{
    TempDir dir;
    const RunResult result = run("bad user!", "sup3r-secret\n", dir.path);
    BOOST_TEST(result.code == 2);
    // The password must not have been consumed into any error output.
    BOOST_TEST(result.out.find("sup3r-secret") == std::string::npos);
    BOOST_TEST(result.err.find("sup3r-secret") == std::string::npos);
}
