/**
 * @file 14_cli_parser_admin_audit_retention.cpp
 * @brief Unit tests: `--admin-audit-retention-days` defaults to 365 and is
 * refused below the hard 30-day floor (zero/negative included), the anti-wipe
 * guard for the audit trails (Milestone 0002 Task 07.0, threat model T-194).
 */
#define BOOST_TEST_MODULE CliParserAdminAuditRetention
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <boost/test/unit_test.hpp>
#include <url_shortener/cli/cli_parser.hpp>

namespace
{
/// Build a mutable argv from string literals for CliParser::parse().
class ArgvBuilder
{
public:
    explicit ArgvBuilder(std::vector<std::string> args)
        : m_storage_(std::move(args))
    {
        m_pointers_.reserve(m_storage_.size());
        for (auto& arg : m_storage_) {
            m_pointers_.push_back(arg.data());
        }
    }

    int argc() const { return static_cast<int>(m_pointers_.size()); }
    char** argv() { return m_pointers_.data(); }

private:
    std::vector<std::string> m_storage_;
    std::vector<char*> m_pointers_;
};

ServerConfig parseConfig(std::vector<std::string> args)
{
    ArgvBuilder argv(std::move(args));
    return CliParser{}.parse(argv.argc(), argv.argv()).config;
}
}  // namespace

// Default: 365 days when the flag is omitted.
BOOST_AUTO_TEST_CASE(defaults_to_365_days)
{
    const ServerConfig cfg = parseConfig({"url_shortener"});
    BOOST_TEST(cfg.admin.admin_audit_retention_days == 365);
}

// The floor value (30) and a larger value are accepted.
BOOST_AUTO_TEST_CASE(accepts_floor_and_above)
{
    BOOST_TEST(parseConfig({"url_shortener", "--admin-audit-retention-days",
                            "30"})
                   .admin.admin_audit_retention_days
               == 30);
    BOOST_TEST(parseConfig({"url_shortener", "--admin-audit-retention-days",
                            "400"})
                   .admin.admin_audit_retention_days
               == 400);
}

// Below the floor, zero, and negative are all refused at startup (fail fast).
BOOST_AUTO_TEST_CASE(refuses_below_floor_zero_and_negative)
{
    BOOST_CHECK_THROW(
        parseConfig({"url_shortener", "--admin-audit-retention-days", "7"}),
        std::invalid_argument);
    BOOST_CHECK_THROW(
        parseConfig({"url_shortener", "--admin-audit-retention-days", "0"}),
        std::invalid_argument);
    BOOST_CHECK_THROW(
        parseConfig({"url_shortener", "--admin-audit-retention-days", "-5"}),
        std::invalid_argument);
}
