#pragma once

#include <chrono>

namespace url_shortener
{

/**
 * @brief Tuning for the admin io-thread resume-loop backoff (close-review
 * R2-N2).
 *
 * The admin `io_context` run loop catches any exception that escapes a
 * completion handler, logs it, and re-enters `run()` so the admin plane keeps
 * serving (close-review H1). Per-request throws are already contained upstream,
 * so a throw out of `run()` is pathological; without a delay, a *persistent*
 * fault (e.g. a sustained allocation failure) would re-throw immediately and
 * spin a CPU core. This config bounds a geometric (doubling) backoff.
 */
struct AdminIoBackoffConfig
{
    ///< The first (and minimum) delay after a throw; the doubling starts here.
    std::chrono::milliseconds min_delay {10};

    ///< The ceiling the doubling saturates at, so a persistent fault settles to
    ///< at most one retry per this interval rather than spinning.
    std::chrono::milliseconds max_delay {1000};

    ///< If `run()` executed for at least this long before throwing, the
    ///< previous fault is treated as resolved and the backoff resets to @ref
    ///< min_delay, so an isolated throw after a long quiet period does not
    ///< inherit a large delay from an old burst.
    std::chrono::milliseconds reset_after {5000};
};

/**
 * @brief Computes the next admin io resume-loop backoff delay (a pure
 * function).
 *
 * Geometric backoff with a reset-on-recovery rule:
 * - If @p run_duration (how long `run()` ran before this throw) is at least
 *   @p cfg.reset_after, the fault is considered transient/recovered and the
 *   delay resets to @p cfg.min_delay.
 * - Otherwise the delay doubles, clamped into `[min_delay, max_delay]`; a
 *   @p previous_delay below @p cfg.min_delay (e.g. `0` on the first throw)
 *   starts the sequence at @p cfg.min_delay.
 *
 * Side-effect free and independent of wall-clock/`io_context` state, so it is
 * unit-tested directly as a pure function.
 * @param previous_delay The delay used after the prior throw (`0` before any).
 * @param run_duration How long `run()` executed before throwing this time.
 * @param cfg The backoff bounds.
 * @return The delay to sleep before re-entering `run()`, in `[min_delay,
 * max_delay]`.
 */
inline std::chrono::milliseconds nextAdminIoBackoff(
    std::chrono::milliseconds previous_delay,
    std::chrono::milliseconds run_duration,
    const AdminIoBackoffConfig& cfg = {})
{
    if (run_duration >= cfg.reset_after) {
        return cfg.min_delay;
    }
    if (previous_delay < cfg.min_delay) {
        return cfg.min_delay;
    }
    const std::chrono::milliseconds doubled = previous_delay * 2;
    return doubled > cfg.max_delay ? cfg.max_delay : doubled;
}

}  // namespace url_shortener
