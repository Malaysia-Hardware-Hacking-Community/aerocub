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
    // Squeaky "hee-hee-hee" giggle when the pet is poked.
    {  0,  60, 1175, 1760, 170, 64},
    { 75,  60, 1319, 1976, 175, 72},
    {150,  60, 1480, 2217, 180, 80},
    {220, 120, 1760, 2349, 165, 96},
};

static const sfx_note_t sfx_curious[] = {
    // Rising "boop?" with a tiny bubble squeak.
    {  0,  70, 1047,  880, 165, 48},
    { 80, 160,  784, 1568, 180, 72},
    {230,  60, 2093, 2349, 110, 96},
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
    // Rubbery "boing" pitched high enough for the small speaker.
    {  0,  70,  520, 1300, 245, 56},
    { 55, 100, 1300,  880, 225, 72},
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

static const sfx_note_t sfx_startup[] = {
    // Sunrise Cmaj9 glass arpeggio over a soft fifth pad.
    {  0, 900,  262,  262,  90, 24},
    {  0, 900,  392,  392,  70, 24},
    { 40, 420,  523,  523, 150, 64},
    {150, 420,  659,  659, 150, 72},
    {260, 440,  784,  784, 155, 80},
    {370, 460,  988,  988, 150, 88},
    {480, 520, 1175, 1175, 155, 96},
    {600, 400, 2349, 2349,  90, 112},
};

static const sfx_note_t sfx_tap[] = {
    // Tiny water droplet for buttons and keys.
    {  0,  45, 1400, 2100, 120, 40},
};

static const sfx_note_t sfx_menu_open[] = {
    {  0,  90,  600, 1200, 150, 40},
    { 70, 120, 1568, 1568, 120, 88},
};

static const sfx_note_t sfx_menu_close[] = {
    {  0,  90, 1200,  600, 145, 40},
    { 70, 120,  523,  523, 125, 56},
};

static const sfx_note_t sfx_confirm[] = {
    // Bright glassy major-chord sparkle.
    {  0, 300,  784,  784, 140, 72},
    { 35, 300, 1319, 1319, 130, 80},
    { 70, 330, 1568, 1568, 130, 88},
    {150, 260, 2093, 2093, 100, 112},
};

static const sfx_note_t sfx_ripple[] = {
    // Pond plip with a faint echo when tapping the floor.
    {  0,  70,  900,  420, 150, 32},
    { 90, 110, 1760, 1680,  80, 64},
};

static const sfx_note_t sfx_yawn[] = {
    {  0, 320,  587,  392, 140, 16},
    {300, 320,  440,  330, 120, 16},
};

static const sfx_note_t sfx_throw[] = {
    // Airy whoosh up and away with a glint as the ball leaves.
    {  0, 120,  880, 1760, 250, 64},
    { 70, 140, 1568, 2349, 235, 100},
};

static const sfx_note_t sfx_crunch[] = {
    // Three chomps: a sharp crack then a crumbly tail, all noise bursts (f0 = 0).
    {  0,  35, 0, 7000, 210, 0},
    { 35,  70, 0, 2600, 150, 0},
    {270,  30, 0, 6000, 200, 0},
    {300,  80, 0, 2200, 145, 0},
    {540,  35, 0, 7500, 210, 0},
    {575,  95, 0, 2400, 140, 0},
};

static const sfx_note_t sfx_record[] = {
    // Rising glass bubble "bloop" that tells the owner the pet is listening.
    {  0,  60,  660, 1046, 200, 48},
    { 45, 120, 1318, 1760, 175, 96},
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
    [PET_SFX_STARTUP]     = SFX_CLIP(sfx_startup),
    [PET_SFX_TAP]         = SFX_CLIP(sfx_tap),
    [PET_SFX_MENU_OPEN]   = SFX_CLIP(sfx_menu_open),
    [PET_SFX_MENU_CLOSE]  = SFX_CLIP(sfx_menu_close),
    [PET_SFX_CONFIRM]     = SFX_CLIP(sfx_confirm),
    [PET_SFX_RIPPLE]      = SFX_CLIP(sfx_ripple),
    [PET_SFX_YAWN]        = SFX_CLIP(sfx_yawn),
    [PET_SFX_THROW]       = SFX_CLIP(sfx_throw),
    [PET_SFX_CRUNCH]      = SFX_CLIP(sfx_crunch),
    [PET_SFX_RECORD]      = SFX_CLIP(sfx_record),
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

// 24 kHz mono s16le, converted from lex_astonishing.ogg with ffmpeg.
enum { RECORDED_RATE = 24000 };
// Embedded files are byte aligned, so samples are read a byte at a time.
extern const uint8_t astonished_start[] asm("_binary_astonished_pcm_start");
extern const uint8_t astonished_end[] asm("_binary_astonished_pcm_end");

static int32_t recorded_sample(uint64_t i)
{
    return (int16_t)(astonished_start[2 * i] | astonished_start[2 * i + 1] << 8);
}

static void render_recorded(int16_t *pcm, unsigned start_frame, unsigned frames, unsigned sample_rate,
                            unsigned channels)
{
    const uint64_t count = (uint64_t)(astonished_end - astonished_start) / 2;
    for (unsigned f = 0; f < frames; ++f) {
        // Linear interpolation from the clip rate to the output rate, in 16.16 fixed point.
        const uint64_t pos = ((uint64_t)(start_frame + f) * RECORDED_RATE << 16) / sample_rate;
        const uint64_t i = pos >> 16;
        if (i + 1 >= count) {
            break;
        }
        const int32_t a = recorded_sample(i), b = recorded_sample(i + 1);
        const int16_t val = (int16_t)(a + (((b - a) * (int32_t)(pos & 0xFFFFU)) >> 16));
        for (unsigned c = 0; c < channels; ++c) {
            pcm[(size_t)f * channels + c] = val;
        }
    }
}

unsigned pet_sfx_duration_ms(pet_sfx_t sfx)
{
    if (sfx == PET_SFX_ASTONISHED) {
        return (unsigned)((astonished_end - astonished_start) / 2 * 1000 / RECORDED_RATE);
    }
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
    if (sfx == PET_SFX_ASTONISHED) {
        render_recorded(pcm, start_frame, frames, sample_rate, channels);
        return;
    }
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
            int32_t sig;
            if (!n->f0_hz) {
                // f0 = 0: white noise held at f1_hz steps, a stateless hash so chunks match.
                uint32_t x = (uint32_t)((uint64_t)t * n->f1_hz / sample_rate) * 2654435761U ^
                             (i + 1U) * 0x9E3779B9U;
                x ^= x >> 15;
                x *= 0x2C1B3C6DU;
                x ^= x >> 12;
                sig = ((int32_t)(int16_t)(x >> 16) * env) >> 8;
            } else {
                const uint16_t ang = (uint16_t)(phase >> 16);
                const int32_t s1 = sin_u16(ang);
                const int32_t s2 = sin_u16((uint16_t)(ang * 2U));
                const int32_t sh_env = (env * env) >> 8;
                sig = ((s1 * env) + (((s2 * (int32_t)n->shimmer) >> 7) * sh_env)) >> 8;
            }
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
