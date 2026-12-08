/**
 * @file 04_fingerprint_config_flags_test.cpp
 * @brief [Unit][Fingerprint] ServerConfig::fingerprint flag/env parsing: the
 * defaults, every --fingerprint-* flag, the validation floors, and the secret
 * API key (env-only, never a flag, never echoed into the help text).
 *
 * If this breaks, first check:
 *   - src/cli_parser.cpp fingerprint_opts declarations and the conversion
 * block.
 *   - FingerprintConfig defaults in include/url_shortener/core/config.hpp.
 */
#define BOOST_TEST_MODULE FingerprintConfigFlags
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <vector>

#include <boost/test/unit_test.hpp>
#include <url_shortener/cli/cli_parser.hpp>

namespace
{
/// Builds a mutable argv from strings for CliParser::parse().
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
}  // namespace

/**
 * [Unit][Fingerprint][normal] With no flags the fingerprint defaults hold
 * (tracking off, provider noop, 25/50/75, pins per subtask 06).
 */
BOOST_AUTO_TEST_CASE(defaults_hold)
{
    ArgvBuilder args({"url_shortener"});
    const ParseResult result = CliParser {}.parse(args.argc(), args.argv());
    const FingerprintConfig& fp = result.config.fingerprint;
    BOOST_CHECK(!fp.tracking_enabled);
    BOOST_CHECK_EQUAL(fp.provider, "noop");
    BOOST_CHECK_EQUAL(fp.risk_medium, 25u);
    BOOST_CHECK_EQUAL(fp.risk_high, 50u);
    BOOST_CHECK_EQUAL(fp.risk_critical, 75u);
    BOOST_CHECK_EQUAL(fp.tracking_rate_limit, 60u);
    BOOST_CHECK_EQUAL(fp.tracking_max_body_bytes, 16384u);
    BOOST_CHECK_EQUAL(fp.tracking_queue_capacity, 512u);
    BOOST_CHECK_EQUAL(fp.tracking_batch_size, 32u);
    BOOST_CHECK_EQUAL(fp.tracking_flush_interval_ms, 500u);
    BOOST_CHECK_EQUAL(fp.tracking_busy_timeout_ms, 250u);
}

/**
 * [Unit][Fingerprint][normal] Every --fingerprint-* flag parses onto the
 * config.
 */
BOOST_AUTO_TEST_CASE(flags_parse)
{
    ArgvBuilder args({"url_shortener",
                      "--fingerprint-tracking-enabled",
                      "true",
                      "--fingerprint-provider",
                      "thumbmark",
                      "--fingerprint-risk-medium",
                      "30",
                      "--fingerprint-risk-high",
                      "60",
                      "--fingerprint-risk-critical",
                      "90",
                      "--fingerprint-tracking-rate-limit",
                      "120",
                      "--fingerprint-tracking-window-seconds",
                      "30",
                      "--fingerprint-tracking-max-body-bytes",
                      "8192",
                      "--fingerprint-tracking-queue-capacity",
                      "256",
                      "--fingerprint-tracking-batch-size",
                      "16",
                      "--fingerprint-tracking-flush-interval-ms",
                      "250",
                      "--fingerprint-tracking-busy-timeout-ms",
                      "100"});
    const ParseResult result = CliParser {}.parse(args.argc(), args.argv());
    const FingerprintConfig& fp = result.config.fingerprint;
    BOOST_CHECK(fp.tracking_enabled);
    BOOST_CHECK_EQUAL(fp.provider, "thumbmark");
    BOOST_CHECK_EQUAL(fp.risk_medium, 30u);
    BOOST_CHECK_EQUAL(fp.risk_high, 60u);
    BOOST_CHECK_EQUAL(fp.risk_critical, 90u);
    BOOST_CHECK_EQUAL(fp.tracking_rate_limit, 120u);
    BOOST_CHECK_EQUAL(fp.tracking_rate_window_seconds, 30u);
    BOOST_CHECK_EQUAL(fp.tracking_max_body_bytes, 8192u);
    BOOST_CHECK_EQUAL(fp.tracking_queue_capacity, 256u);
    BOOST_CHECK_EQUAL(fp.tracking_batch_size, 16u);
    BOOST_CHECK_EQUAL(fp.tracking_flush_interval_ms, 250u);
    BOOST_CHECK_EQUAL(fp.tracking_busy_timeout_ms, 100u);
}

/**
 * [Unit][Fingerprint][invalid] An unknown provider is rejected.
 */
BOOST_AUTO_TEST_CASE(invalid_provider_rejected)
{
    ArgvBuilder args(
        {"url_shortener", "--fingerprint-provider", "fingerprintjs"});
    BOOST_CHECK_THROW(CliParser {}.parse(args.argc(), args.argv()),
                      std::invalid_argument);
}

/**
 * [Unit][Fingerprint][invalid] Out-of-order risk thresholds are rejected.
 */
BOOST_AUTO_TEST_CASE(unordered_thresholds_rejected)
{
    ArgvBuilder args({"url_shortener",
                      "--fingerprint-risk-medium",
                      "60",
                      "--fingerprint-risk-high",
                      "50"});
    BOOST_CHECK_THROW(CliParser {}.parse(args.argc(), args.argv()),
                      std::invalid_argument);
}

/**
 * [Unit][Fingerprint][invalid] A zero throttle window and a batch size larger
 * than the queue are rejected.
 */
BOOST_AUTO_TEST_CASE(bound_violations_rejected)
{
    {
        ArgvBuilder args(
            {"url_shortener", "--fingerprint-tracking-window-seconds", "0"});
        BOOST_CHECK_THROW(CliParser {}.parse(args.argc(), args.argv()),
                          std::invalid_argument);
    }
    {
        ArgvBuilder args({"url_shortener",
                          "--fingerprint-tracking-queue-capacity",
                          "10",
                          "--fingerprint-tracking-batch-size",
                          "32"});
        BOOST_CHECK_THROW(CliParser {}.parse(args.argc(), args.argv()),
                          std::invalid_argument);
    }
    {
        ArgvBuilder args({"url_shortener",
                          "--max-request-body-bytes",
                          "4096",
                          "--fingerprint-tracking-max-body-bytes",
                          "8192"});
        BOOST_CHECK_THROW(CliParser {}.parse(args.argc(), args.argv()),
                          std::invalid_argument);
    }
}

/**
 * [Unit][Fingerprint][invalid] The Fingerprint Pro API key is env-only — there
 * is no flag for it (an attempted flag is an unknown option).
 */
BOOST_AUTO_TEST_CASE(api_key_has_no_flag)
{
    ArgvBuilder args(
        {"url_shortener", "--fingerprint-pro-api-key", "secret-123"});
    BOOST_CHECK_THROW(CliParser {}.parse(args.argc(), args.argv()),
                      std::invalid_argument);
}

/**
 * [Unit][Fingerprint][normal] The API key is read from the environment, held on
 * the config, and never echoed into the help text (secret; T-216).
 */
BOOST_AUTO_TEST_CASE(api_key_from_env_never_in_help)
{
    const char* const key_name = "URL_SHORTENER_FINGERPRINT_PRO_API_KEY";
    const std::string sentinel = "super-secret-pro-key-abcdef";
    ::setenv(key_name, sentinel.c_str(), 1);

    {
        ArgvBuilder args({"url_shortener"});
        const ParseResult result = CliParser {}.parse(args.argc(), args.argv());
        BOOST_CHECK_EQUAL(result.config.fingerprint.pro_api_key, sentinel);
    }
    {
        // --help renders the visible options and must never contain the secret.
        ArgvBuilder args({"url_shortener", "--help"});
        const ParseResult result = CliParser {}.parse(args.argc(), args.argv());
        BOOST_CHECK(result.help_requested);
        BOOST_CHECK(result.help_text.find(sentinel) == std::string::npos);
    }

    ::unsetenv(key_name);
}
