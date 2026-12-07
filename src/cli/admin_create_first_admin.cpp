#include "url_shortener/cli/admin_create_first_admin.hpp"

#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <iostream>
#include <optional>
#include <string>

#include <openssl/crypto.h>

#include "url_shortener/admin/service/admin_auth_store.hpp"
#include "url_shortener/core/config.hpp"
#include "url_shortener/security/auth_audit_log_repository.hpp"
#include "url_shortener/security/first_admin_bootstrap.hpp"
#include "url_shortener/security/password_hasher.hpp"
#include "url_shortener/security/user_credentials.hpp"
#include "url_shortener/security/user_credentials_repository.hpp"
#include "url_shortener/security/username_grammar.hpp"
#include "url_shortener/storage/sql/sql_admin_audit_repository.hpp"

#if defined(__unix__) || defined(__APPLE__)
#    include <termios.h>
#    include <unistd.h>
#endif

namespace url_shortener::cli
{

namespace
{

///< Minimum accepted first-admin password length (threat model R17/T-145). A
///< short/empty password is the only unauthenticated account-creation path.
constexpr std::size_t kMinPasswordLength = 8;

///< Maximum accepted stdin password length in bytes; a longer line is rejected
///< rather than buffered unbounded (local heap-DoS, review #7).
constexpr std::size_t kMaxPasswordLength = 1024;

#if defined(__unix__) || defined(__APPLE__)
///< Saved terminal attributes for the echo-off read, restored by the signal
///< handler if the operator interrupts the read (review #6). Only valid while
///< @ref g_termios_saved is non-zero.
struct termios g_saved_termios;
volatile sig_atomic_t g_termios_saved = 0;

/**
 * @brief Signal handler that restores terminal echo before the signal's default
 * action runs, so an interrupted no-echo read never leaves the terminal
 * unusable.
 * @param sig The delivered signal number.
 */
extern "C" void restore_echo_on_signal(int sig)
{
    if (g_termios_saved != 0) {
        ::tcsetattr(STDIN_FILENO, TCSANOW, &g_saved_termios);
    }
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}

/**
 * @brief RAII guard that disables terminal echo for a stdin read and restores
 * it on every exit path, including SIGINT/SIGTERM (review #6).
 */
class EchoOffGuard
{
public:
    EchoOffGuard()
    {
        is_tty_ = ::isatty(STDIN_FILENO) == 1;
        if (!is_tty_) {
            return;
        }
        if (::tcgetattr(STDIN_FILENO, &g_saved_termios) != 0) {
            is_tty_ = false;
            return;
        }
        prev_sigint_ = std::signal(SIGINT, restore_echo_on_signal);
        prev_sigterm_ = std::signal(SIGTERM, restore_echo_on_signal);
        termios quiet = g_saved_termios;
        quiet.c_lflag &= ~static_cast<tcflag_t>(ECHO);
        if (::tcsetattr(STDIN_FILENO, TCSANOW, &quiet) != 0) {
            restore();
            is_tty_ = false;
            return;
        }
        g_termios_saved = 1;
    }

    ~EchoOffGuard()
    {
        restore();
    }

    EchoOffGuard(const EchoOffGuard&) = delete;
    EchoOffGuard& operator=(const EchoOffGuard&) = delete;

    ///< `true` when stdin is an interactive terminal with echo suppressed.
    bool is_tty() const
    {
        return is_tty_;
    }

private:
    void restore()
    {
        if (g_termios_saved != 0) {
            ::tcsetattr(STDIN_FILENO, TCSANOW, &g_saved_termios);
            g_termios_saved = 0;
            std::signal(SIGINT, prev_sigint_);
            std::signal(SIGTERM, prev_sigterm_);
        }
    }

    bool is_tty_ = false;
    void (*prev_sigint_)(int) = SIG_DFL;
    void (*prev_sigterm_)(int) = SIG_DFL;
};
#endif

/**
 * @brief Zeroizes a plaintext secret in place when it goes out of scope.
 */
class SecretScrubber
{
public:
    explicit SecretScrubber(std::string& secret) : secret_(secret) {}
    ~SecretScrubber()
    {
        if (!secret_.empty()) {
            OPENSSL_cleanse(&secret_[0], secret_.size());
        }
    }
    SecretScrubber(const SecretScrubber&) = delete;
    SecretScrubber& operator=(const SecretScrubber&) = delete;

private:
    std::string& secret_;
};

/**
 * @brief Reads one line as the password from `std::cin`, bounded in length,
 * with echo disabled when stdin is a TTY (threat model R17/#6/#7).
 *
 * Reads at most @ref kMaxPasswordLength bytes before the newline; a longer line
 * sets @p too_long and drains the rest. Strips a single trailing `\r\n`/`\n`.
 * Never echoes or logs the value.
 * @param[out] password Receives the raw password (CR/LF stripped).
 * @param[out] too_long Set when the input exceeded the length cap.
 * @return `true` when a line (possibly empty) was read; `false` on a stream
 * error before any data.
 */
bool read_password_from_stdin(std::string& password, bool& too_long)
{
    too_long = false;
    password.clear();

#if defined(__unix__) || defined(__APPLE__)
    EchoOffGuard guard;
    const bool is_tty = guard.is_tty();
#else
    const bool is_tty = false;
#endif

    char ch = '\0';
    bool read_any = false;
    while (std::cin.get(ch)) {
        read_any = true;
        if (ch == '\n') {
            break;
        }
        if (password.size() >= kMaxPasswordLength) {
            too_long = true;
            // Drain the remainder of the line so nothing is left on stdin.
            while (std::cin.get(ch) && ch != '\n') {
            }
            break;
        }
        password.push_back(ch);
    }

#if defined(__unix__) || defined(__APPLE__)
    if (is_tty) {
        std::cerr << '\n';  // the suppressed Enter leaves the cursor in place
    }
#else
    (void)is_tty;
#endif

    // Strip exactly one trailing CR (CRLF-piped input), after the newline was
    // already consumed by get() above.
    if (!password.empty() && password.back() == '\r') {
        password.pop_back();
    }
    return read_any;
}

/**
 * @brief Whether a string is empty or contains only ASCII whitespace.
 * @param value The string to inspect.
 * @return `true` when @p value has no non-whitespace byte.
 */
bool is_blank(const std::string& value)
{
    for (const unsigned char ch : value) {
        if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n'
            && ch != '\f' && ch != '\v')
        {
            return false;
        }
    }
    return true;
}

/**
 * @brief Whether a string contains an embedded NUL byte.
 * @param value The string to inspect.
 * @return `true` when any byte is `0x00`.
 */
bool has_nul(const std::string& value)
{
    return value.find('\0') != std::string::npos;
}

}  // namespace

int RunAdminCreateFirstAdmin(const AdminCreateFirstAdminOptions& options,
                             const ServerConfig& config)
{
    // ONE canonical username grammar across the whole system (Task 07.0,
    // T-191): lower-case the supplied name, then require
    // `^[a-z0-9][a-z0-9._-]{2,63}$` and refuse the reserved routing words. The
    // lower-cased form is what is stored, so the CLI and the `user.*` commands
    // share one identity.
    const std::optional<std::string> username =
        url_shortener::security::normalizeUsername(options.username);
    if (!username.has_value()) {
        std::cerr << "admin-create-first-admin: --username must match "
                     "^[a-z0-9][a-z0-9._-]{2,63}$ (3-64 bytes, lower-cased) and "
                     "must not be a reserved word\n";
        return 2;
    }

    // Read the password from stdin ONLY (never argv/env), before touching the
    // store, so a bad store config does not leave the terminal with echo off.
    std::string password;
    SecretScrubber scrub(password);  // zeroize on every exit path (review #7).
    bool too_long = false;
    if (!read_password_from_stdin(password, too_long)) {
        std::cerr << "admin-create-first-admin: failed to read password from "
                     "stdin\n";
        return 2;
    }
    if (too_long) {
        std::cerr << "admin-create-first-admin: password exceeds "
                  << kMaxPasswordLength << " bytes\n";
        return 2;
    }
    if (has_nul(password)) {
        std::cerr << "admin-create-first-admin: password must not contain a "
                     "NUL byte\n";
        return 2;
    }
    if (is_blank(password)) {
        std::cerr << "admin-create-first-admin: password must not be empty\n";
        return 2;
    }
    if (password.size() < kMinPasswordLength) {
        std::cerr << "admin-create-first-admin: password must be at least "
                  << kMinPasswordLength << " characters\n";
        return 2;
    }

    // Resolve the SAME store the server uses, from the same config (R16/R17).
    std::string store_path;
    try {
        admin::AdminAuthStore store(config.admin.data_dir);
        store_path = store.path();

        UserCredentialsRepository users(store.session());
        PasswordHasher hasher;
        AuthAuditLogRepository broker_audit(store.session());
        FirstAdminBootstrap bootstrap(users, hasher, broker_audit);

        // Atomic check-then-create (review #8): BEGIN IMMEDIATE takes the SQLite
        // write lock up front, so two concurrent bootstraps with DIFFERENT
        // usernames cannot both pass the "no admin" check - the second blocks on
        // the lock, then sees the committed admin and is refused.
        store.session() << "BEGIN IMMEDIATE";
        try {
            if (users.activeAdminExists()) {
                store.session() << "ROLLBACK";
                std::cerr << "admin-create-first-admin: an active admin already "
                             "exists\n";
                return 3;
            }
            // createFirstAdmin ignores its return (the passwordHash is never
            // printed).
            bootstrap.createFirstAdmin(*username, password);
            store.session() << "COMMIT";
        }
        catch (...) {
            store.session() << "ROLLBACK";
            throw;
        }
    }
    catch (const AdminAlreadyExistsError&) {
        std::cerr << "admin-create-first-admin: an active admin already "
                     "exists\n";
        return 3;
    }
    catch (const admin::AdminAuthStoreError& ex) {
        std::cerr << "admin-create-first-admin: " << ex.what() << '\n';
        return 4;
    }
    catch (const std::exception&) {
        // Value-free: never surface a SOCI/DSN message.
        std::cerr << "admin-create-first-admin: failed to create the first "
                     "admin\n";
        return 4;
    }

    // Record the bootstrap into the unified admin audit trail (one trail, ADR
    // 0004 §8). Best-effort: the admin already exists if this fails, so a trail
    // write failure must not undo the creation; it is reported, not fatal.
    try {
        storage::sql::SqlAdminAuditRepository audit(store_path);
        storage::AdminAuditRecord row;
        row.occurred_at = std::chrono::duration_cast<std::chrono::seconds>(
                              std::chrono::system_clock::now().time_since_epoch())
                              .count();
        row.console_user = *username;
        row.transport = "cli";
        row.action = "admin.create_first_admin";
        row.target_type = "user";
        row.target_id = *username;
        row.result = "success";
        std::string error;
        if (!audit.append(row, &error)) {
            std::cerr << "admin-create-first-admin: warning: audit write "
                         "failed\n";
        }
    }
    catch (const std::exception&) {
        std::cerr << "admin-create-first-admin: warning: audit write failed\n";
    }

    std::cout << "Created first admin user '" << *username << "'.\n";
    return 0;
}

}  // namespace url_shortener::cli
