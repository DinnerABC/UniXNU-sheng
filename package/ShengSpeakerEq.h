/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Small fixed-point speaker EQ for the board's 48 kHz stereo playback path.
 * This initial one-band profile is an experimental gentle presence-region cut,
 * not a port of Dolby DAP or a speaker-protection model. */
#ifndef SHENG_SPEAKER_EQ_H
#define SHENG_SPEAKER_EQ_H
#include <stdint.h>

typedef struct {
    int32_t x1, x2, y1, y2;
} ShengSpeakerEqChannel;

typedef struct {
    uint64_t next_period;
    uint32_t valid;
    ShengSpeakerEqChannel channel[2];
} ShengSpeakerEqState;

/* RBJ peaking EQ, 48 kHz, 3.5 kHz, -1 dB, Q 0.85, coefficients in Q2.30.
 * The attenuating preset does not increase full-scale headroom requirements. */
#define SHENG_SPEAKER_EQ_Q30 1073741824LL
#define SHENG_SPEAKER_EQ_B0  1048514417LL
#define SHENG_SPEAKER_EQ_B1 -1509909779LL
#define SHENG_SPEAKER_EQ_B2   635012921LL
#define SHENG_SPEAKER_EQ_A1 -1509909779LL
#define SHENG_SPEAKER_EQ_A2   609785514LL

static inline void sheng_speaker_eq_reset(ShengSpeakerEqState *state) {
    state->next_period = 0;
    state->valid = 0;
    for (unsigned ch = 0; ch < 2; ++ch) {
        state->channel[ch].x1 = 0;
        state->channel[ch].x2 = 0;
        state->channel[ch].y1 = 0;
        state->channel[ch].y2 = 0;
    }
}

static inline int16_t sheng_speaker_eq_sample(ShengSpeakerEqChannel *state, int16_t sample) {
    const int32_t x = sample;
    const int64_t acc = SHENG_SPEAKER_EQ_B0 * x + SHENG_SPEAKER_EQ_B1 * state->x1 +
        SHENG_SPEAKER_EQ_B2 * state->x2 - SHENG_SPEAKER_EQ_A1 * state->y1 - SHENG_SPEAKER_EQ_A2 * state->y2;
    const int64_t rounded = acc >= 0 ? (acc + SHENG_SPEAKER_EQ_Q30 / 2) / SHENG_SPEAKER_EQ_Q30
                                     : (acc - SHENG_SPEAKER_EQ_Q30 / 2) / SHENG_SPEAKER_EQ_Q30;
    const int32_t y = rounded > INT16_MAX ? INT16_MAX : rounded < INT16_MIN ? INT16_MIN : (int32_t)rounded;
    state->x2 = state->x1;
    state->x1 = x;
    state->y2 = state->y1;
    state->y1 = y;
    return (int16_t)y;
}

/* Called once for each DSP period. A skipped/repositioned period starts a new
 * filter history so stale samples cannot ring into the new playback position. */
static inline void sheng_speaker_eq_process(ShengSpeakerEqState *state, int16_t *stereo, uint32_t frames, uint64_t period) {
    if (!state->valid || state->next_period != period) sheng_speaker_eq_reset(state);
    for (uint32_t frame = 0; frame < frames; ++frame)
        for (unsigned ch = 0; ch < 2; ++ch)
            stereo[frame * 2 + ch] = sheng_speaker_eq_sample(&state->channel[ch], stereo[frame * 2 + ch]);
    state->next_period = period + 1;
    state->valid = 1;
}

#endif
