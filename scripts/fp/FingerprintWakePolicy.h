/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Pure host-testable policy state machine for lockscreen idle hardware touch wake-submit
 * and 3-consecutive-failure anti-lockout temporary password fallback. */
#ifndef SHENG_FP_WAKE_POLICY_H
#define SHENG_FP_WAKE_POLICY_H

#include <stdint.h>

#define SHENG_FP_MAX_LOCK_FAILURES   3u
#define SHENG_FP_TEMP_WITHDRAW_SEC   60.0
#define SHENG_FP_WAKE_COOLDOWN_SEC   3.0

typedef struct {
    uint32_t consecutive_lock_failures;
    double temp_withdraw_until;
    double wake_cooldown_until;
} ShengFpWakePolicyState;

static inline int sheng_fp_wake_is_temp_withdrawn(const ShengFpWakePolicyState *st, double now)
{
    if (!st) return 0;
    return st->temp_withdraw_until > 0.0 && now < st->temp_withdraw_until;
}

/* Refresh temporary password fallback state.
 * Clears temporary withdrawal immediately when the screen unlocks or when the 60 s window elapses.
 * Returns 1 while the virtual smartcard should remain temporarily withdrawn, 0 otherwise. */
static inline int sheng_fp_wake_refresh_fallback(ShengFpWakePolicyState *st, int screen_locked, double now)
{
    if (!st) return 0;
    if (!screen_locked) {
        st->consecutive_lock_failures = 0;
        st->temp_withdraw_until = 0.0;
        return 0;
    }
    if (st->temp_withdraw_until > 0.0 && now >= st->temp_withdraw_until) {
        st->temp_withdraw_until = 0.0;
        return 0;
    }
    return st->temp_withdraw_until > 0.0 ? 1 : 0;
}

/* Decide whether the lockscreen idle hardware touch watcher is allowed to arm/poll/submit.
 * All 5 preconditions must hold simultaneously:
 *   1. screen_locked != 0
 *   2. display_awake != 0
 *   3. card_present != 0 (and not temporarily withdrawn)
 *   4. !verifying && !has_receipt
 *   5. outside wake_cooldown_until */
static inline int sheng_fp_wake_should_watch(const ShengFpWakePolicyState *st,
                                             int screen_locked,
                                             int display_awake,
                                             int card_present,
                                             int verifying,
                                             int has_receipt,
                                             double now)
{
    if (!st) return 0;
    if (!screen_locked || !display_awake || !card_present) return 0;
    if (verifying || has_receipt) return 0;
    if (sheng_fp_wake_is_temp_withdrawn(st, now)) return 0;
    if (st->wake_cooldown_until > 0.0 && now < st->wake_cooldown_until) return 0;
    return 1;
}

/* Record that a lockscreen hardware touch triggered wake-submit. */
static inline void sheng_fp_wake_record_submit(ShengFpWakePolicyState *st, double now)
{
    if (!st) return;
    st->wake_cooldown_until = now + SHENG_FP_WAKE_COOLDOWN_SEC;
}

/* Record completion of a CTK VERIFY hardware operation.
 * Always enforces a post-verify cooldown so a resting finger does not immediately re-trigger.
 * Returns 1 if 3 consecutive lockscreen failures just triggered the 60 s temporary password fallback. */
static inline int sheng_fp_wake_record_verify(ShengFpWakePolicyState *st, int success, int screen_locked, double now)
{
    if (!st) return 0;
    st->wake_cooldown_until = now + SHENG_FP_WAKE_COOLDOWN_SEC;
    if (success || !screen_locked) {
        st->consecutive_lock_failures = 0;
        if (success) st->temp_withdraw_until = 0.0;
        return 0;
    }
    st->consecutive_lock_failures++;
    if (st->consecutive_lock_failures >= SHENG_FP_MAX_LOCK_FAILURES) {
        st->consecutive_lock_failures = 0;
        st->temp_withdraw_until = now + SHENG_FP_TEMP_WITHDRAW_SEC;
        return 1;
    }
    return 0;
}

#endif
