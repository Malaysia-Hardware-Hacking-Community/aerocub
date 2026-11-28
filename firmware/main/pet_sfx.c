#include "pet_sfx.h"

#include <stddef.h>
#include <string.h>

typedef struct {
    uint16_t start_ms;
    uint16_t dur_ms;
    uint16_t f0_hz;
    uint16_t f1_hz;
    uint8_t gain;
    uint8_t shimmer;
} sfx_note_t;

typedef struct {
    const sfx_note_t *notes;
    uint8_t count;
} sfx_clip_t;

// Quarter-wave sine table (0..pi/2 scaled to 0..32767) for click-free integer synthesis.
static const int16_t sine_q[65] = {
        0,   804,  1608,  2410,  3212,  4011,  4808,  5602,
     6393,  7179,  7962,  8739,  9512, 10278, 11039, 11793,
    12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530,
    18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
    23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790,
    27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
    30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971,
    32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
    32767,
};

static const sfx_note_t sfx_happy[] = {
    {  0,  95, 1047, 1109, 175, 56},
    { 70, 135, 1319, 1397, 190, 72},
};

static const sfx_note_t sfx_curious[] = {
    {  0, 155,  784,  988, 175, 48},
};

static const sfx_note_t sfx_angry[] = {
    {  0,  95,  330,  262, 185, 24},
    {105, 115,  262,  208, 195, 24},
};

static const sfx_note_t sfx_feed[] = {
    // Liquid dew bloop followed by a bright two-note sip chime.
    {  0,  70,  440, 1120, 185, 40},
    { 85,  90,  880, 1175, 165, 64},
    {155, 120, 1319, 1319, 180, 80},
};

static const sfx_note_t sfx_play_bounce[] = {
    {  0,  65,  320,  740, 185, 32},
    { 55,  80,  740,  560, 150, 48},
};

static const sfx_note_t sfx_play_return[] = {
    {  0,  75,  784,  784, 155, 56},
    { 55,  80,  988,  988, 165, 64},
    {110, 110, 1175, 1210, 180, 76},
};

static const sfx_note_t sfx_play_stop[] = {
    {  0, 105,  659,  587, 165, 32},
    { 95, 135,  523,  440, 160, 24},
};

static const sfx_note_t sfx_clean[] = {
    // Frutiger Aero bubble-pop cluster + shimmering glass finish.
    {  0,  60,  500, 1260, 165, 40},
    { 65,  60,  680, 1580, 175, 48},
    {130,  65,  840, 1860, 180, 56},
    {195, 160, 1047, 1047, 155, 88},
    {225, 135, 1568, 1568, 145, 96},
};

static const sfx_note_t sfx_wave[] = {
    {  0,  75,  784,  784, 150, 56},
    { 60,  75,  988,  988, 160, 64},
    {120,  80, 1175, 1175, 170, 72},
    {180, 115, 1568, 1568, 175, 84},
};

static const sfx_note_t sfx_reply[] = {
    // Two-syllable glassy vocal chirp when a voice thought bubble arrives.
    {  0,  80,  698,  880, 175, 52},
    { 85, 105,  784, 1047, 185, 68},
};

static const sfx_note_t sfx_error[] = {
    {  0,  90,  294,  277, 170, 16},
    {105, 105,  247,  220, 170, 16},
};

#define SFX_CLIP(arr) { (arr), (uint8_t)(sizeof(arr) / sizeof((arr)[0])) }

static const sfx_clip_t clips[PET_SFX_COUNT] = {
    [PET_SFX_NONE]        = { NULL, 0 },
    [PET_SFX_HAPPY]       = SFX_CLIP(sfx_happy),
    [PET_SFX_CURIOUS]     = SFX_CLIP(sfx_curious),
    [PET_SFX_ANGRY]       = SFX_CLIP(sfx_angry),
    [PET_SFX_FEED]        = SFX_CLIP(sfx_feed),
    [PET_SFX_PLAY_BOUNCE] = SFX_CLIP(sfx_play_bounce),
    [PET_SFX_PLAY_RETURN] = SFX_CLIP(sfx_play_return),
    [PET_SFX_PLAY_STOP]   = SFX_CLIP(sfx_play_stop),
    [PET_SFX_CLEAN]       = SFX_CLIP(sfx_clean),
    [PET_SFX_WAVE]        = SFX_CLIP(sfx_wave),
    [PET_SFX_REPLY]       = SFX_CLIP(sfx_reply),
    [PET_SFX_ERROR]       = SFX_CLIP(sfx_error),
};

static int32_t sin_u16(uint16_t angle)
{
    const unsigned quad = angle >> 14;
    unsigned q = angle & 0x3FFFU;
    if (quad & 1U) {
        q = 0x4000U - q;
    }
    int32_t val;
    if (q >= 0x4000U) {
        val = sine_q[64];
    } else {
        const unsigned idx = q >> 8;
        const unsigned frac = q & 0xFFU;
        val = sine_q[idx] + (((int32_t)(sine_q[idx + 1] - sine_q[idx]) * (int32_t)frac) >> 8);
    }
    return (quad & 2U) ? -val : val;
}

unsigned pet_sfx_duration_ms(pet_sfx_t sfx)
{
    if ((unsigned)sfx >= PET_SFX_COUNT || !clips[sfx].count) {
        return 0;
    }
    unsigned total = 0;
    for (unsigned i = 0; i < clips[sfx].count; ++i) {
        const unsigned end = (unsigned)clips[sfx].notes[i].start_ms + clips[sfx].notes[i].dur_ms;
        if (end > total) {
            total = end;
        }
    }
    return total;
}

void pet_sfx_render(pet_sfx_t sfx, int16_t *pcm, unsigned start_frame, unsigned frames,
                    unsigned sample_rate, unsigned channels)
{
    if (!pcm || !frames || !sample_rate || !channels) {
        return;
    }
    memset(pcm, 0, (size_t)frames * channels * sizeof(*pcm));
    if ((unsigned)sfx >= PET_SFX_COUNT || !clips[sfx].count) {
        return;
    }

    const unsigned end_frame = start_frame + frames;
    const sfx_clip_t *clip = &clips[sfx];
    for (unsigned i = 0; i < clip->count; ++i) {
        const sfx_note_t *n = &clip->notes[i];
        const unsigned n_start = (unsigned)((uint64_t)n->start_ms * sample_rate / 1000U);
        const unsigned n_dur = (unsigned)((uint64_t)n->dur_ms * sample_rate / 1000U);
        if (!n_dur) {
            continue;
        }
        const unsigned n_end = n_start + n_dur;
        const unsigned f_from = start_frame > n_start ? start_frame : n_start;
        const unsigned f_to = end_frame < n_end ? end_frame : n_end;
        if (f_from >= f_to) {
            continue;
        }

        unsigned attack = (unsigned)((uint64_t)6 * sample_rate / 1000U);
        if (attack < 1U) {
            attack = 1U;
        }
        if (attack > n_dur / 3U) {
            attack = n_dur / 3U ? n_dur / 3U : 1U;
        }
        const unsigned decay_len = n_dur > attack ? n_dur - attack : 1U;

        const uint32_t inc0 = (uint32_t)(((uint64_t)n->f0_hz << 32) / sample_rate);
        const int64_t dinc = (((int64_t)n->f1_hz - (int64_t)n->f0_hz) << 32) /
                             ((int64_t)sample_rate * (int64_t)n_dur);
        const int64_t t0 = (int64_t)(f_from - n_start);
        uint32_t phase = (uint32_t)((uint64_t)inc0 * (uint64_t)t0 +
                                    (uint64_t)((dinc * t0 * (t0 - 1)) / 2));
        int64_t inc = (int64_t)inc0 + dinc * t0;

        for (unsigned f = f_from; f < f_to; ++f) {
            const unsigned t = f - n_start;
            int32_t env;
            if (t < attack) {
                env = (int32_t)((t * 256U) / attack);
            } else {
                const int32_t q = (int32_t)(((n_dur - t) * 256U) / decay_len);
                env = (q * q) >> 8;
            }
            const uint16_t ang = (uint16_t)(phase >> 16);
            const int32_t s1 = sin_u16(ang);
            const int32_t s2 = sin_u16((uint16_t)(ang * 2U));
            const int32_t sh_env = (env * env) >> 8;
            const int32_t sig = ((s1 * env) + (((s2 * (int32_t)n->shimmer) >> 7) * sh_env)) >> 8;
            const int32_t val = (sig * (int32_t)n->gain) >> 9;

            int16_t *slot = pcm + (size_t)(f - start_frame) * channels;
            int32_t mixed = (int32_t)slot[0] + val;
            if (mixed > 32767) {
                mixed = 32767;
            } else if (mixed < -32767) {
                mixed = -32767;
            }
            for (unsigned ch = 0; ch < channels; ++ch) {
                slot[ch] = (int16_t)mixed;
            }
            phase += (uint32_t)inc;
            inc += dinc;
        }
    }
}
