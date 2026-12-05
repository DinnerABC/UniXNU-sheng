// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host ASan/UBSan tests for scripts/fp/FingerprintWakePolicy.h.
#include <assert.h>
#include <stdio.h>
#include "../../scripts/fp/FingerprintWakePolicy.h"

int main(void) {
    ShengFpWakePolicyState st = {0};

    /* All 5 preconditions required for idle lockscreen watching */
    assert(sheng_fp_wake_should_watch(&st, 0, 1, 1, 0, 0, 10.0) == 0); /* unlocked desktop */
    assert(sheng_fp_wake_should_watch(&st, 1, 0, 1, 0, 0, 10.0) == 0); /* display asleep */
    assert(sheng_fp_wake_should_watch(&st, 1, 1, 0, 0, 0, 10.0) == 0); /* smartcard absent (password mode) */
    assert(sheng_fp_wake_should_watch(&st, 1, 1, 1, 1, 0, 10.0) == 0); /* active CTK verification */
    assert(sheng_fp_wake_should_watch(&st, 1, 1, 1, 0, 1, 10.0) == 0); /* receipt pending */
    assert(sheng_fp_wake_should_watch(&st, 1, 1, 1, 0, 0, 10.0) == 1); /* all 5 hold */

    /* Wake-submit enforces 3 s cooldown */
    sheng_fp_wake_record_submit(&st, 10.0);
    assert(sheng_fp_wake_should_watch(&st, 1, 1, 1, 0, 0, 10.5) == 0);
    assert(sheng_fp_wake_should_watch(&st, 1, 1, 1, 0, 0, 12.9) == 0);
    assert(sheng_fp_wake_should_watch(&st, 1, 1, 1, 0, 0, 13.0) == 1);

    /* Desktop failures do not trigger lockscreen fallback */
    assert(sheng_fp_wake_record_verify(&st, 0, 0, 20.0) == 0);
    assert(st.consecutive_lock_failures == 0);
    assert(sheng_fp_wake_is_temp_withdrawn(&st, 20.0) == 0);

    /* 3 consecutive lockscreen failures trigger 60 s temporary withdrawal */
    assert(sheng_fp_wake_record_verify(&st, 0, 1, 30.0) == 0);
    assert(st.consecutive_lock_failures == 1);
    assert(sheng_fp_wake_should_watch(&st, 1, 1, 1, 0, 0, 31.0) == 0); /* post-verify cooldown */
    assert(sheng_fp_wake_should_watch(&st, 1, 1, 1, 0, 0, 33.0) == 1);

    assert(sheng_fp_wake_record_verify(&st, 0, 1, 35.0) == 0);
    assert(st.consecutive_lock_failures == 2);

    /* Success resets failure count */
    assert(sheng_fp_wake_record_verify(&st, 1, 1, 40.0) == 0);
    assert(st.consecutive_lock_failures == 0);

    /* Three fresh failures trigger fallback */
    assert(sheng_fp_wake_record_verify(&st, 0, 1, 50.0) == 0);
    assert(sheng_fp_wake_record_verify(&st, 0, 1, 55.0) == 0);
    assert(sheng_fp_wake_record_verify(&st, 0, 1, 60.0) == 1);
    assert(st.consecutive_lock_failures == 0);
    assert(sheng_fp_wake_is_temp_withdrawn(&st, 60.0) == 1);
    assert(sheng_fp_wake_refresh_fallback(&st, 1, 60.5) == 1);
    assert(sheng_fp_wake_should_watch(&st, 1, 1, 1, 0, 0, 70.0) == 0); /* blocked during fallback */

    /* Auto-restores after 60 s while still locked */
    assert(sheng_fp_wake_refresh_fallback(&st, 1, 119.9) == 1);
    assert(sheng_fp_wake_refresh_fallback(&st, 1, 120.0) == 0);
    assert(sheng_fp_wake_is_temp_withdrawn(&st, 120.0) == 0);
    assert(sheng_fp_wake_should_watch(&st, 1, 1, 1, 0, 0, 120.0) == 1);

    /* Unlocking via password immediately restores smartcard without waiting 60 s */
    assert(sheng_fp_wake_record_verify(&st, 0, 1, 200.0) == 0);
    assert(sheng_fp_wake_record_verify(&st, 0, 1, 205.0) == 0);
    assert(sheng_fp_wake_record_verify(&st, 0, 1, 210.0) == 1);
    assert(sheng_fp_wake_refresh_fallback(&st, 1, 215.0) == 1);
    assert(sheng_fp_wake_refresh_fallback(&st, 0, 216.0) == 0);
    assert(sheng_fp_wake_is_temp_withdrawn(&st, 216.0) == 0);

    printf("PASS: fingerprint wake policy host tests\n");
    return 0;
}
