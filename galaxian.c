#include "galaxian.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define PI 3.14159265f

#define PLAYER_W 52
#define PLAYER_H 48
#define PLAYER_Y (SCREEN_HEIGHT - 80)
#define PLAYER_SPEED 300.0f /* px per second */

#define ALIEN_W 44
#define ALIEN_H 32
#define SLOT_W 56
#define SLOT_H 60
#define FORMATION_Y 80
#define FORMATION_MARGIN 0
#define FORMATION_SPEED 30.0f
#define FORMATION_HALF_SPAN 296.0f /* 4.5 slots + full alien width */
#define FORMATION_MIN_X (FORMATION_MARGIN + FORMATION_HALF_SPAN)
#define FORMATION_MAX_X (SCREEN_WIDTH - FORMATION_MARGIN - FORMATION_HALF_SPAN)

#define BULLET_W 5
#define BULLET_H 14
#define PLAYER_BULLET_SPEED (420.0f * VSCALE)
#define ENEMY_BULLET_SPEED (190.0f * VSCALE)

#define SAMPLE_RATE 44100
#define MELODY_OCTAVE_DIV 2.0f /* arcade pitch runs through an extra divider */

/* The playfield is now portrait (9:16), so vertical speeds and dive timings
 * are scaled relative to the original 480-line layout. */
#define VSCALE (SCREEN_HEIGHT / 480.0f)

#define EXPLOSION_TIME 350
#define PLAYER_EXPLOSION_TIME 1000
#define GAMEOVER_TIME 5000
#define GAMEOVER_ANIM_TIME 1300
#define TITLE_OUT_TIME 700
#define INVULN_TIME 2000

/* ------------------------------------------------------------------------- */
/*  Pixel-art sprites (1 char = one square pixel, drawn at 2x)                */
/* ------------------------------------------------------------------------- */

static const char *const SPRITE_ESCORT_A[] = {
    " ##   .   ## ",
    " ### ... ### ",
    "  ###...###  ",
    "    .....    ",
    " ....+.+.... ",
    " .  .....  . ",
    "     . .     ",
    "     . .     ",
};

static const char *const SPRITE_ESCORT_B[] = {
    "     .       ",
    "#   ...   #  ",
    "## ..... ##  ",
    "###.....###  ",
    "   .+.+.     ",
    "...........  ",
    ".   . .   .  ",
    "    . .      ",
};

static const char *const SPRITE_ESCORT_C[] = {
    "             ",
    "       .     ",
    "   ## ... ## ",
    "  ####...####",
    "  #  .....  #",
    "   ...+.+... ",
    "  .  .....  .",
    "  .   . .   .",
};

static const char *const SPRITE_FLAGSHIP_A[] = {
    "     +     ",
    ".   +++    ",
    ".  +++++  .",
    ".#++#+#++#.",
    ".####+####.",
    "..#######..",
    " ..# # #.. ",
    "  .. # ..  ",
    "   . # .   ",
    "     #     ",
    "     #     ",
};

static const char *const SPRITE_PLAYER[] = {
    "     ...     ",
    "    .....    ",
    "   .......   ",
    "   .......   ",
    "   .  .  .   ",
    " #   #.#   # ",
    " #   #.#   # ",
    "###  #.#  ###",
    "### ##.## ###",
    "######.######",
    "######.######",
    "#### #.# ####",
    "###  # #  ###",
    "###  # #  ###",
    "###       ###",
    " #         # ",
};

static const int FLAGSHIP_VALUES[3] = { 150, 200, 300 };

/* ------------------------------------------------------------------------- */
/*  Small helpers                                                            */
/* ------------------------------------------------------------------------- */

static bool rects_overlap(float ax, float ay, float aw, float ah,
                          float bx, float by, float bw, float bh)
{
    return ax < bx + bw && ax + aw > bx && ay < by + bh && ay + ah > by;
}

static int row_count(int row)
{
    static const int counts[] = { 2, 6, 8, 10, 10, 10 };
    return counts[row];
}

static AlienType row_type(int row)
{
    static const AlienType types[] = { ALIEN_FLAGSHIP, ALIEN_RED, ALIEN_PURPLE,
                                       ALIEN_BLUE, ALIEN_BLUE, ALIEN_BLUE };
    return types[row];
}

static float slot_x(const Game *game, int row, int col)
{
    int n = row_count(row);
    return game->formation_x + (col - (n - 1) / 2.0f) * SLOT_W;
}

static float slot_y(int row)
{
    return FORMATION_Y + row * SLOT_H;
}

static bool any_player_bullet_active(const Game *game)
{
    for (int i = 0; i < MAX_BULLETS; i++)
        if (game->bullets[i].active)
            return true;
    return false;
}

/* ------------------------------------------------------------------------- */
/*  Sound: tiny square/noise synth in the spirit of Galaxian's analog voices  */
/* ------------------------------------------------------------------------- */

static void audio_callback(void *userdata, Uint8 *stream, int len)
{
    Game *game = userdata;
    Sint16 *out = (Sint16 *)stream;
    int samples = len / (int)sizeof(Sint16);

    SDL_memset(stream, 0, len);

    for (int i = 0; i < samples; i++) {
        int mix = 0;

        for (int v = 0; v < MAX_VOICES; v++) {
            Voice *voice = &game->voices[v];
            if (!voice->active)
                continue;

            float t = voice->elapsed / voice->duration;
            if (t >= 1.0f) {
                voice->active = false;
                continue;
            }

            float freq = voice->freq + (voice->freq_end - voice->freq) * t;
            voice->phase += freq / SAMPLE_RATE;
            if (voice->phase >= 1.0f)
                voice->phase -= 1.0f;

            float sample;
            if (voice->type == 1) {
                voice->noise_state = voice->noise_state * 1664525u + 1013904223u;
                sample = ((voice->noise_state >> 15) & 1) ? 0.6f : -0.6f;
            } else {
                sample = voice->phase < 0.5f ? 0.5f : -0.5f;
            }

            /* Short attack ramp avoids clicks, then either sustain or decay */
            float attack = voice->elapsed / 0.004f;
            if (attack > 1.0f)
                attack = 1.0f;
            float env = attack;
            if (!voice->sustain) {
                float decay = 1.0f - t;
                if (decay < 0.0f)
                    decay = 0.0f;
                env *= decay * decay;
            }

            mix += (int)(sample * env * voice->volume * 12000.0f);
            voice->elapsed += 1.0f / SAMPLE_RATE;
        }

        /* Continuous swarm hum: three detuned square tones swept by a shared
         * LFO, modelled on Galaxian's 555-based background sound. */
        if (game->swarm_on) {
            static const float hum_base[3] = { 138.7f, 189.8f, 267.2f };
            static const float hum_ratio[3] = { 1.83f, 1.89f, 1.97f };
            float cv = 0.5f + 0.5f * sinf(game->swarm_lfo);

            for (int k = 0; k < game->swarm_tones && k < 3; k++) {
                float f = hum_base[k] * (1.0f + (hum_ratio[k] - 1.0f) * cv);
                game->swarm_phase[k] += f / SAMPLE_RATE;
                if (game->swarm_phase[k] >= 1.0f)
                    game->swarm_phase[k] -= 1.0f;
                mix += game->swarm_phase[k] < 0.5f ? 300 : -300;
            }

            game->swarm_lfo += 2.0f * PI * game->swarm_rate / SAMPLE_RATE;
            if (game->swarm_lfo > 2.0f * PI)
                game->swarm_lfo -= 2.0f * PI;
        }

        if (mix > 32767)
            mix = 32767;
        if (mix < -32768)
            mix = -32768;
        out[i] = (Sint16)mix;
    }
}

static void play_sound(Game *game, int type, float freq, float freq_end,
                       float duration, float volume)
{
    if (!game->audio || game->mode != MODE_PLAY)
        return;

    SDL_LockAudioDevice(game->audio);
    for (int i = 2; i < MAX_VOICES; i++) {   /* 0 = melody, 1 = dive siren */
        Voice *v = &game->voices[i];
        if (!v->active) {
            v->active = true;
            v->sustain = false;
            v->phase = 0;
            v->freq = freq;
            v->freq_end = freq_end;
            v->duration = duration;
            v->elapsed = 0;
            v->volume = volume;
            v->type = type;
            v->noise_state = (Uint32)SDL_GetTicks() * 2654435761u + i * 7919u;
            break;
        }
    }
    SDL_UnlockAudioDevice(game->audio);
}

/* Note sequences extracted from the Galaxian program ROM (Scott Tunstall's
 * annotated disassembly): pitch table @ $17A9, duration table @ $17C8.
 * Hardware pitch: f = 1.536 MHz / (256 - pitch) / 8. */
typedef struct {
    Uint16 freq;
    Uint8 frames;
} Note;

static const Note SOUND_GAME_START[] = {
    { 4000, 1 }, { 3765, 1 }, { 3368, 1 }, { 3000, 1 }, { 2667, 1 }, { 2526, 1 },
    { 2233, 1 }, { 2000, 1 }, { 1882, 1 }, { 1684, 1 }, { 1500, 1 }, { 750, 4 },
    { 1000, 4 }, { 750, 4 }, { 1000, 4 }, { 1263, 4 }, { 1000, 4 }, { 1263, 4 },
    { 1500, 4 }, { 1263, 4 }, { 1500, 4 }, { 2000, 8 }, { 8000, 8 }, { 750, 4 },
    { 1000, 4 }, { 750, 4 }, { 1000, 4 }, { 1263, 4 }, { 1000, 4 }, { 1263, 4 },
    { 1500, 4 }, { 1263, 4 }, { 1500, 4 }, { 2000, 8 }, { 8000, 8 }, { 1263, 4 },
    { 1123, 2 }, { 1193, 2 }, { 1123, 2 }, { 1193, 2 }, { 1123, 2 }, { 1193, 2 },
    { 1123, 2 }, { 1193, 2 }, { 1123, 2 }, { 1193, 2 }, { 1123, 2 }, { 1193, 2 },
    { 1123, 2 }, { 1193, 2 }, { 1123, 2 }, { 1193, 2 }, { 1000, 1 }, { 1123, 1 },
    { 1263, 1 }, { 1333, 1 }, { 1500, 1 }, { 1684, 1 }, { 1882, 1 }, { 2000, 1 },
    { 1000, 1 }, { 1123, 1 }, { 1263, 1 }, { 1333, 1 }, { 1500, 1 }, { 1684, 1 },
    { 1882, 1 }, { 2000, 1 }, { 1000, 1 }, { 1123, 1 }, { 1263, 1 }, { 1333, 1 },
    { 1500, 1 }, { 1684, 1 }, { 1882, 1 }, { 2000, 1 }, { 1000, 1 }, { 1123, 1 },
    { 1263, 1 }, { 1333, 1 }, { 1500, 1 }, { 1684, 1 }, { 1882, 1 }, { 2000, 1 },
};
#define SOUND_GAME_START_COUNT ((int)(sizeof SOUND_GAME_START / sizeof SOUND_GAME_START[0]))

static const Note SOUND_ALIEN_DEATH[] = {
    { 1684, 1 }, { 1500, 1 }, { 1333, 1 }, { 1263, 1 }, { 1123, 1 }, { 1000, 1 },
    { 1684, 1 }, { 1500, 1 }, { 1333, 1 }, { 1263, 1 }, { 1123, 1 }, { 1000, 1 },
    { 1000, 1 }, { 1123, 1 }, { 1263, 1 }, { 1333, 1 }, { 1500, 1 }, { 1684, 1 },
    { 1882, 1 }, { 2000, 1 }, { 2233, 1 }, { 2526, 1 }, { 2667, 1 }, { 3000, 1 },
    { 3368, 1 }, { 3765, 1 }, { 3368, 1 }, { 3000, 1 }, { 2667, 1 }, { 2526, 1 },
    { 2233, 1 }, { 2526, 1 }, { 2667, 1 },
};
#define SOUND_ALIEN_DEATH_COUNT ((int)(sizeof SOUND_ALIEN_DEATH / sizeof SOUND_ALIEN_DEATH[0]))

static const Note SOUND_FLAGSHIP_DEATH[] = {
    { 1000, 1 }, { 946, 1 }, { 842, 1 }, { 750, 1 }, { 842, 1 }, { 1000, 1 },
    { 1123, 1 }, { 1263, 1 }, { 1333, 1 }, { 1500, 1 }, { 1587, 1 }, { 8000, 2 },
    { 1500, 1 }, { 1333, 1 }, { 1263, 1 }, { 1123, 1 }, { 1000, 1 }, { 1123, 1 },
    { 1333, 1 }, { 1500, 1 }, { 1684, 1 }, { 1882, 1 }, { 2000, 1 }, { 2110, 1 },
    { 8000, 2 }, { 2000, 1 }, { 1882, 1 }, { 1684, 1 }, { 1500, 1 }, { 1684, 1 },
    { 2000, 1 }, { 2233, 1 }, { 2526, 1 }, { 2667, 1 }, { 3000, 1 }, { 3200, 1 },
    { 8000, 2 }, { 3000, 1 }, { 2667, 1 }, { 2526, 1 }, { 2233, 1 }, { 2000, 1 },
    { 2233, 1 }, { 2667, 1 }, { 3000, 1 }, { 3368, 1 }, { 3765, 1 }, { 4000, 1 },
    { 4267, 1 }, { 3556, 2 },
};
#define SOUND_FLAGSHIP_DEATH_COUNT ((int)(sizeof SOUND_FLAGSHIP_DEATH / sizeof SOUND_FLAGSHIP_DEATH[0]))

static const Note *melody_notes;
static int melody_count;
static int melody_index;
static Uint32 melody_next;
static float melody_volume;
static bool intro_playing;

static void play_sequence(const Note *notes, int count, float volume)
{
    melody_notes = notes;
    melody_count = count;
    melody_index = 0;
    melody_next = SDL_GetTicks();
    melody_volume = volume;
}

static void update_melody(Game *game, Uint32 now)
{
    if (!melody_notes || now < melody_next)
        return;

    if (game->mode != MODE_PLAY || melody_index >= melody_count) {
        melody_notes = NULL;
        intro_playing = false;
        if (game->audio) {
            SDL_LockAudioDevice(game->audio);
            game->voices[0].active = false;
            SDL_UnlockAudioDevice(game->audio);
        }
        return;
    }

    const Note *n = &melody_notes[melody_index++];
    float dur = n->frames / 60.6f;

    if (game->audio) {
        SDL_LockAudioDevice(game->audio);
        Voice *v = &game->voices[0];
        if (!v->active) {
            v->active = true;
            v->sustain = true;
            v->phase = 0;
            v->elapsed = 0;
            v->duration = 1.0e9f;
            v->type = 0;
        }
        v->freq = (float)n->freq / MELODY_OCTAVE_DIV;
        v->freq_end = (float)n->freq / MELODY_OCTAVE_DIV;
        v->volume = melody_volume;
        SDL_UnlockAudioDevice(game->audio);
    }

    melody_next = now + (Uint32)(dur * 1000.0f);
}

/* Continuous siren: dive pitch follows the lowest diving alien; during the
 * game-over animation it swoops down as the letters spiral into place. */
static void update_siren(Game *game)
{
    if (!game->audio)
        return;

    bool on = false;
    bool noise_on = false;
    float freq = 0.0f;
    float vol = 0.0f;
    float noise_vol = 0.0f;

    if (game->mode == MODE_PLAY) {
        float progress = -1.0f;
        for (int i = 0; i < MAX_ALIENS; i++) {
            const Alien *a = &game->aliens[i];
            if (a->active && a->diving && a->dive_t > progress)
                progress = a->dive_t;
        }
        if (progress >= 0.0f) {
            if (progress > 1.0f)
                progress = 1.0f;
            on = true;
            vol = 0.06f;
            freq = 900.0f - 600.0f * progress;
        }
    } else if (game->mode == MODE_GAMEOVER) {
        Uint32 elapsed = SDL_GetTicks() - game->mode_timer;
        if (elapsed < GAMEOVER_ANIM_TIME) {
            /* Descending explosion while the letters fly in */
            float t = (float)elapsed / GAMEOVER_ANIM_TIME;
            on = true;
            noise_on = true;
            freq = 1500.0f - 1200.0f * t;
            vol = 0.10f;
            noise_vol = 0.18f * (1.0f - 0.4f * t);
        } else if (elapsed < GAMEOVER_ANIM_TIME + 900) {
            /* Keep falling and fade out once the words are assembled */
            float t = (float)(elapsed - GAMEOVER_ANIM_TIME) / 900.0f;
            on = true;
            noise_on = true;
            freq = 300.0f - 240.0f * t;
            vol = 0.10f * (1.0f - t);
            noise_vol = 0.108f * (1.0f - t);
        }
    } else if (game->mode == MODE_ATTRACT) {
        Uint32 now = SDL_GetTicks();
        if (game->starting) {
            /* Title spirals out */
            float t = (float)(now - game->mode_timer) / TITLE_OUT_TIME;
            if (t < 1.0f) {
                on = true;
                noise_on = true;
                freq = 1500.0f - 1300.0f * t;
                vol = 0.07f * (1.0f - 0.5f * t);
                noise_vol = 0.05f * (1.0f - t);
            }
        } else {
            /* Title spirals in */
            Uint32 elapsed = now - game->title_anim;
            if (elapsed < (Uint32)GAMEOVER_ANIM_TIME) {
                float t = (float)elapsed / GAMEOVER_ANIM_TIME;
                on = true;
                noise_on = true;
                freq = 200.0f + 1400.0f * t;
                vol = 0.06f;
                noise_vol = 0.04f * (1.0f - t);
            }
        }
    }

    SDL_LockAudioDevice(game->audio);

    Voice *v = &game->voices[1];
    if (!on) {
        v->active = false;
    } else {
        if (!v->active) {
            v->active = true;
            v->phase = 0;
            v->elapsed = 0;
            v->duration = 1.0e9f;
            v->type = 0;
            v->sustain = true;
        }
        v->freq = freq;
        v->freq_end = freq;
        v->volume = vol;
    }

    Voice *n = &game->voices[2];
    if (!noise_on) {
        n->active = false;
    } else {
        if (!n->active) {
            n->active = true;
            n->phase = 0;
            n->elapsed = 0;
            n->duration = 1.0e9f;
            n->type = 1;
            n->sustain = true;
            n->noise_state = (Uint32)SDL_GetTicks() * 2654435761u;
        }
        n->volume = noise_vol;
    }

    SDL_UnlockAudioDevice(game->audio);
}

/* ------------------------------------------------------------------------- */
/*  Explosions                                                               */
/* ------------------------------------------------------------------------- */

static void spawn_explosion(Game *game, float x, float y, bool big)
{
    for (int i = 0; i < MAX_EXPLOSIONS; i++) {
        Explosion *e = &game->explosions[i];
        if (!e->active) {
            e->x = x;
            e->y = y;
            e->start = SDL_GetTicks();
            e->active = true;
            e->big = big;
            return;
        }
    }
}

static void update_explosions(Game *game, Uint32 now)
{
    for (int i = 0; i < MAX_EXPLOSIONS; i++) {
        Explosion *e = &game->explosions[i];
        if (!e->active)
            continue;
        Uint32 dur = e->big ? PLAYER_EXPLOSION_TIME : EXPLOSION_TIME;
        if (now - e->start >= dur)
            e->active = false;
    }
}

/* ------------------------------------------------------------------------- */
/*  Bullets                                                                  */
/* ------------------------------------------------------------------------- */

static void spawn_player_bullet(Game *game)
{
    for (int i = 0; i < MAX_BULLETS; i++) {
        Bullet *b = &game->bullets[i];
        if (!b->active) {
            b->x = game->player_x + PLAYER_W / 2.0f - BULLET_W / 2.0f;
            b->y = PLAYER_Y - BULLET_H;
            b->vx = 0;
            b->vy = -PLAYER_BULLET_SPEED;
            b->active = true;
            b->enemy = false;
            return;
        }
    }
}

static void spawn_enemy_bullet(Game *game, float x, float y)
{
    for (int i = 0; i < MAX_ENEMY_BULLETS; i++) {
        Bullet *b = &game->enemy_bullets[i];
        if (!b->active) {
            b->x = x;
            b->y = y;
            b->vx = 0;
            b->vy = ENEMY_BULLET_SPEED; /* always straight down */
            b->active = true;
            b->enemy = true;
            return;
        }
    }
}

/* ------------------------------------------------------------------------- */
/*  Game state setup                                                         */
/* ------------------------------------------------------------------------- */

static void spawn_formation(Game *game)
{
    memset(game->aliens, 0, sizeof game->aliens);
    game->alien_count = 0;
    game->formation_x = SCREEN_WIDTH / 2.0f;
    game->formation_dir = 1;
    game->melee = false;

    for (int row = 0; row < 6; row++) {
        for (int col = 0; col < row_count(row); col++) {
            Alien *a = &game->aliens[game->alien_count];
            a->type = row_type(row);
            a->row = row;
            a->col = col;
            a->x = slot_x(game, row, col);
            a->y = slot_y(row);
            a->active = true;
            a->escort_lead = -1;
            game->alien_count++;
        }
    }

    for (int i = 0; i < MAX_ALIENS; i++)
        if (!game->aliens[i].active)
            game->aliens[i].escort_lead = -1;
}

static void reset_player(Game *game)
{
    game->player_x = (SCREEN_WIDTH - PLAYER_W) / 2.0f;
    game->player_alive = true;
    game->player_exploding = false;
    game->invuln_until = SDL_GetTicks() + INVULN_TIME;
}

static void enter_attract(Game *game)
{
    game->mode = MODE_ATTRACT;
    game->lives = 3;
    game->score = 0;
    game->wave = 1;
    game->formation_speed = FORMATION_SPEED;
    memset(game->bullets, 0, sizeof game->bullets);
    memset(game->enemy_bullets, 0, sizeof game->enemy_bullets);
    spawn_formation(game);
    reset_player(game);
    game->next_dive = SDL_GetTicks() + 1000;
    game->title_anim = SDL_GetTicks();
    game->starting = false;
}

static void start_game(Game *game)
{
    game->mode = MODE_PLAY;
    game->lives = 3;
    game->score = 0;
    game->wave = 1;
    game->next_extra_life = 7000;
    game->formation_speed = FORMATION_SPEED;
    memset(game->bullets, 0, sizeof game->bullets);
    memset(game->enemy_bullets, 0, sizeof game->enemy_bullets);
    memset(game->explosions, 0, sizeof game->explosions);
    spawn_formation(game);
    reset_player(game);
    game->next_dive = SDL_GetTicks() + 2000;
    play_sequence(SOUND_GAME_START, SOUND_GAME_START_COUNT, 0.18f);
    intro_playing = true;
}

/* ------------------------------------------------------------------------- */
/*  Alien dives                                                              */
/* ------------------------------------------------------------------------- */

static void start_dive(Game *game, int index)
{
    Alien *a = &game->aliens[index];

    a->diving = true;
    a->returning = false;
    a->dive_t = 0;
    a->dive_x0 = a->x;
    a->dive_y0 = a->y;
    a->dive_target_x = game->player_x;
    a->dive_swing = (a->x < game->player_x) ? 1.0f : -1.0f;
    a->next_shot = SDL_GetTicks() + 300;

    switch (a->type) {
    case ALIEN_BLUE: a->dive_duration = 2.2f; break;
    case ALIEN_PURPLE: a->dive_duration = 1.9f; break;
    case ALIEN_RED: a->dive_duration = 1.7f; break;
    case ALIEN_FLAGSHIP: a->dive_duration = 1.9f; break;
    }
    a->dive_duration *= VSCALE;
}

static void attach_escorts(Game *game, int flagship_index)
{
    Alien *f = &game->aliens[flagship_index];
    f->escorts_at_dive = 0;
    f->escorts_alive = 0;

    for (int slot = 0; slot < 2; slot++) {
        int best = -1;
        float best_dist = 1e9f;
        for (int i = 0; i < MAX_ALIENS; i++) {
            Alien *a = &game->aliens[i];
            if (!a->active || a->type != ALIEN_RED || a->diving ||
                a->returning || a->escort_lead >= 0)
                continue;
            float d = fabsf(a->x - f->x);
            if (d < best_dist) {
                best_dist = d;
                best = i;
            }
        }
        if (best < 0)
            break;

        Alien *e = &game->aliens[best];
        e->escort_lead = flagship_index;
        e->escort_side = (slot == 0) ? -1.0f : 1.0f;
        f->escorts_at_dive++;
        f->escorts_alive++;
    }
}

static void maybe_shoot(Game *game, Alien *a, Uint32 now)
{
    if (now < a->next_shot)
        return;

    int active = 0;
    for (int i = 0; i < MAX_ENEMY_BULLETS; i++)
        if (game->enemy_bullets[i].active)
            active++;
    if (active >= 14)
        return;

    spawn_enemy_bullet(game, a->x + ALIEN_W / 2.0f, a->y + ALIEN_H);
    a->next_shot = now + 450 + rand() % 450;
}

static void finish_dive(Game *game, int index)
{
    Alien *a = &game->aliens[index];

    /* Release escorts */
    for (int i = 0; i < MAX_ALIENS; i++) {
        Alien *e = &game->aliens[i];
        if (e->active && e->escort_lead == index) {
            e->escort_lead = -1;
            e->diving = false;
            e->returning = true;
        }
    }

    if (game->melee && game->mode == MODE_PLAY) {
        /* Melee: attack again immediately from the top */
        a->diving = true;
        a->dive_t = 0;
        a->y = -ALIEN_H;
        a->dive_y0 = -ALIEN_H;
        a->dive_x0 = a->x;
        a->dive_target_x = game->player_x;
        a->dive_swing = (a->x < game->player_x) ? 1.0f : -1.0f;
        return;
    }

    a->diving = false;
    a->returning = true;
}

static void kill_alien(Game *game, int index, bool demo)
{
    Alien *a = &game->aliens[index];
    if (!a->active)
        return;

    spawn_explosion(game, a->x + ALIEN_W / 2.0f, a->y + ALIEN_H / 2.0f, false);

    if (a->escort_lead >= 0) {
        Alien *lead = &game->aliens[a->escort_lead];
        if (lead->active && lead->escorts_alive > 0)
            lead->escorts_alive--;
    }

    if (a->type == ALIEN_FLAGSHIP && a->diving) {
        for (int i = 0; i < MAX_ALIENS; i++) {
            Alien *e = &game->aliens[i];
            if (e->active && e->escort_lead == index) {
                e->escort_lead = -1;
                e->diving = true;
                e->returning = false;
                e->dive_t = 0.3f;
                e->dive_x0 = e->x;
                e->dive_y0 = e->y;
                e->dive_duration = 1.6f;
                e->dive_target_x = game->player_x;
                e->dive_swing = (e->x < game->player_x) ? 1.0f : -1.0f;
                e->next_shot = SDL_GetTicks() + 400;
            }
        }
    }

    a->active = false;
    game->alien_count--;

    if (demo)
        return;

    int value;
    switch (a->type) {
    case ALIEN_BLUE:
        value = a->diving ? 60 : 30;
        break;
    case ALIEN_PURPLE:
        value = a->diving ? 80 : 40;
        break;
    case ALIEN_RED:
        value = a->diving ? 100 : 50;
        break;
    default:
        if (!a->diving) {
            value = 60;
        } else if (a->escorts_at_dive == 2 && a->escorts_alive == 0) {
            value = 800;
        } else {
            int n = a->escorts_alive;
            if (n > 2)
                n = 2;
            value = FLAGSHIP_VALUES[n];
        }
        break;
    }

    game->score += value;
    if (a->type == ALIEN_FLAGSHIP)
        play_sequence(SOUND_FLAGSHIP_DEATH, SOUND_FLAGSHIP_DEATH_COUNT, 0.25f);
    else
        play_sequence(SOUND_ALIEN_DEATH, SOUND_ALIEN_DEATH_COUNT, 0.22f);
    while (game->score >= game->next_extra_life) {
        game->lives++;
        game->next_extra_life += 7000;
        play_sound(game, 0, 660.0f, 1320.0f, 0.3f, 0.4f);
    }
}

static void hit_player(Game *game, Uint32 now)
{
    if (!game->player_alive || game->player_exploding)
        return;

    game->player_alive = false;
    game->player_exploding = true;
    game->player_explode_start = now;
    game->lives--;

    play_sound(game, 1, 0.0f, 0.0f, 0.5f, 0.7f);
    play_sequence(SOUND_FLAGSHIP_DEATH, SOUND_FLAGSHIP_DEATH_COUNT, 0.25f);

    spawn_explosion(game, game->player_x + PLAYER_W / 2.0f,
                    PLAYER_Y + PLAYER_H / 2.0f, true);

    for (int i = 0; i < MAX_ENEMY_BULLETS; i++)
        game->enemy_bullets[i].active = false;
}

/* ------------------------------------------------------------------------- */
/*  Per-frame updates                                                        */
/* ------------------------------------------------------------------------- */

static void update_formation(Game *game, float dt)
{
    game->formation_x += game->formation_dir * game->formation_speed * dt;

    if (game->formation_x > FORMATION_MAX_X) {
        game->formation_x = FORMATION_MAX_X;
        game->formation_dir = -1;
    } else if (game->formation_x < FORMATION_MIN_X) {
        game->formation_x = FORMATION_MIN_X;
        game->formation_dir = 1;
    }

    for (int i = 0; i < MAX_ALIENS; i++) {
        Alien *a = &game->aliens[i];
        if (!a->active || a->diving || a->returning || a->escort_lead >= 0)
            continue;
        a->x = slot_x(game, a->row, a->col);
        /* Gentle bob so the swarm feels alive without flipping the sprites */
        a->y = slot_y(a->row) + sinf(SDL_GetTicks() * 0.006f + a->col * 0.5f) * 2.0f;
    }
}

static int count_divers(const Game *game)
{
    int n = 0;
    for (int i = 0; i < MAX_ALIENS; i++) {
        const Alien *a = &game->aliens[i];
        if (a->active && (a->diving || a->escort_lead >= 0))
            n++;
    }
    return n;
}

/* How many aliens may be attacking at once: one at the start, more as the
 * wave is thinned out and as the player reaches later waves. */
static int allowed_divers(const Game *game)
{
    float cleared = 1.0f - (float)game->alien_count / 46.0f;
    int allowed = 1 + (game->wave - 1) / 2;

    if (cleared > 0.4f)
        allowed++;
    if (cleared > 0.7f)
        allowed++;
    if (cleared > 0.9f)
        allowed++;
    if (game->melee)
        allowed += 2;
    if (allowed > 6)
        allowed = 6;
    return allowed;
}

static void schedule_dive(Game *game, Uint32 now, bool demo)
{
    if (game->alien_count == 0 || now < game->next_dive)
        return;

    float cleared = 1.0f - (float)game->alien_count / 46.0f;
    if (cleared < 0.0f)
        cleared = 0.0f;

    if (!demo && count_divers(game) >= allowed_divers(game)) {
        game->next_dive = now + 200;
        return;
    }

    Uint32 interval;
    if (demo) {
        interval = 900 + rand() % 600;
    } else if (game->melee) {
        interval = 300 + rand() % 300;
    } else {
        int base = 2200 - game->wave * 120 - (int)(cleared * 900);
        if (base < 600)
            base = 600;
        interval = base + rand() % 600;
    }
    game->next_dive = now + interval;

    int candidates[MAX_ALIENS];
    int n = 0;
    for (int i = 0; i < MAX_ALIENS; i++) {
        Alien *a = &game->aliens[i];
        if (a->active && !a->diving && !a->returning && a->escort_lead < 0)
            candidates[n++] = i;
    }
    if (n == 0)
        return;

    int pick = candidates[rand() % n];

    /* Flagships bring their escort convoy once the wave is warmed up */
    if (!demo && game->aliens[pick].type == ALIEN_FLAGSHIP &&
        (cleared > 0.25f || game->wave > 1)) {
        attach_escorts(game, pick);
        start_dive(game, pick);
        return;
    }

    start_dive(game, pick);
}

static void update_dives(Game *game, float dt, Uint32 now, bool demo)
{
    schedule_dive(game, now, demo);

    for (int i = 0; i < MAX_ALIENS; i++) {
        Alien *a = &game->aliens[i];
        if (!a->active)
            continue;

        /* Escorts ride along with their flagship */
        if (a->escort_lead >= 0) {
            Alien *lead = &game->aliens[a->escort_lead];
            if (lead->active && lead->diving) {
                a->x = lead->x + a->escort_side * 60.0f;
                a->y = lead->y + 40.0f;
                maybe_shoot(game, a, now);
                continue;
            }
            a->escort_lead = -1;
        }

        if (a->returning) {
            float tx = slot_x(game, a->row, a->col);
            float ty = slot_y(a->row);
            a->x += (tx - a->x) * dt * 6.0f;
            a->y += 160.0f * dt;
            if (a->y >= ty) {
                a->y = ty;
                a->x = tx;
                a->returning = false;
            }
            continue;
        }

        if (!a->diving)
            continue;

        a->dive_t += dt / a->dive_duration;
        float t = a->dive_t;

        if (t >= 1.0f) {
            finish_dive(game, i);
            continue;
        }

        a->y = a->dive_y0 + (SCREEN_HEIGHT + 50.0f - a->dive_y0) * t;

        float amp, freq;
        switch (a->type) {
        case ALIEN_BLUE: amp = 55.0f; freq = 1.6f; break;
        case ALIEN_PURPLE: amp = 115.0f; freq = 1.1f; break;
        case ALIEN_RED: amp = 75.0f; freq = 1.3f; break;
        default: amp = 70.0f; freq = 1.3f; break;
        }

        float base = a->dive_x0 + (a->dive_target_x - a->dive_x0) * t;
        a->x = base + sinf(t * PI * freq) * amp * a->dive_swing;

        if (game->melee && !demo)
            a->x += (game->player_x - a->x) * dt * 1.2f;

        if (a->x < 0)
            a->x = 0;
        if (a->x > SCREEN_WIDTH - ALIEN_W)
            a->x = SCREEN_WIDTH - ALIEN_W;

        maybe_shoot(game, a, now);
    }
}

static void update_bullets(Game *game, float dt, Uint32 now, bool demo)
{
    /* Player shots */
    for (int i = 0; i < MAX_BULLETS; i++) {
        Bullet *b = &game->bullets[i];
        if (!b->active)
            continue;

        b->x += b->vx * dt;
        b->y += b->vy * dt;
        if (b->y + BULLET_H < 0) {
            b->active = false;
            continue;
        }

        for (int j = 0; j < MAX_ALIENS; j++) {
            Alien *a = &game->aliens[j];
            if (!a->active)
                continue;
            if (rects_overlap(b->x, b->y, BULLET_W, BULLET_H,
                              a->x, a->y, ALIEN_W, ALIEN_H)) {
                b->active = false;
                kill_alien(game, j, demo);
                break;
            }
        }
    }

    /* Enemy shots */
    for (int i = 0; i < MAX_ENEMY_BULLETS; i++) {
        Bullet *b = &game->enemy_bullets[i];
        if (!b->active)
            continue;

        b->x += b->vx * dt;
        b->y += b->vy * dt;

        if (b->y > SCREEN_HEIGHT + BULLET_H || b->x < -BULLET_W ||
            b->x > SCREEN_WIDTH) {
            b->active = false;
            continue;
        }

        if (!demo && game->player_alive && now >= game->invuln_until &&
            rects_overlap(b->x, b->y, BULLET_W, BULLET_H,
                          game->player_x, PLAYER_Y, PLAYER_W, PLAYER_H)) {
            b->active = false;
            hit_player(game, now);
        }
    }
}

static void update_player(Game *game, float dt)
{
    if (!game->player_alive || game->player_exploding)
        return;

    const Uint8 *keys = SDL_GetKeyboardState(NULL);
    if (keys[SDL_SCANCODE_LEFT] || keys[SDL_SCANCODE_A])
        game->player_x -= PLAYER_SPEED * dt;
    if (keys[SDL_SCANCODE_RIGHT] || keys[SDL_SCANCODE_D])
        game->player_x += PLAYER_SPEED * dt;

    if (game->player_x < 0)
        game->player_x = 0;
    if (game->player_x > SCREEN_WIDTH - PLAYER_W)
        game->player_x = SCREEN_WIDTH - PLAYER_W;
}

static void update_demo_player(Game *game, float dt, Uint32 now)
{
    static Uint32 demo_next_shot = 0;

    /* Chase the lowest diving alien */
    float target = SCREEN_WIDTH / 2.0f;
    Alien *best = NULL;
    for (int i = 0; i < MAX_ALIENS; i++) {
        Alien *a = &game->aliens[i];
        if (a->active && a->diving && (!best || a->y > best->y))
            best = a;
    }
    if (best)
        target = best->x + ALIEN_W / 2.0f - PLAYER_W / 2.0f;

    float diff = target - game->player_x;
    float step = PLAYER_SPEED * 0.8f * dt;
    if (fabsf(diff) < step)
        game->player_x = target;
    else
        game->player_x += diff > 0 ? step : -step;

    if (game->player_x < 0)
        game->player_x = 0;
    if (game->player_x > SCREEN_WIDTH - PLAYER_W)
        game->player_x = SCREEN_WIDTH - PLAYER_W;

    if (best && !any_player_bullet_active(game) && now >= demo_next_shot) {
        spawn_player_bullet(game);
        demo_next_shot = now + 500;
    }
}

static void check_player_hits(Game *game, Uint32 now)
{
    if (!game->player_alive || now < game->invuln_until)
        return;

    for (int i = 0; i < MAX_ALIENS; i++) {
        Alien *a = &game->aliens[i];
        if (!a->active)
            continue;
        if (rects_overlap(a->x, a->y, ALIEN_W, ALIEN_H,
                          game->player_x, PLAYER_Y, PLAYER_W, PLAYER_H)) {
            kill_alien(game, i, false);
            hit_player(game, now);
            break;
        }
    }
}

static void check_wave(Game *game)
{
    if (game->alien_count == 0) {
        if (game->mode == MODE_PLAY) {
            game->wave++;
            if (game->formation_speed < 70.0f)
                game->formation_speed += 6.0f;
        }
        spawn_formation(game);
        memset(game->enemy_bullets, 0, sizeof game->enemy_bullets);
        return;
    }

    if (game->mode == MODE_PLAY && game->alien_count <= 6)
        game->melee = true;
}

/* ------------------------------------------------------------------------- */
/*  Public API                                                               */
/* ------------------------------------------------------------------------- */

bool initGame(Game *game)
{
    memset(game, 0, sizeof *game);
    srand((unsigned)time(NULL));

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }

    /* Largest exact 3:4 window: 90% of the display height (target 3x cap) */
    int win_h = SCREEN_HEIGHT * DEFAULT_SCALE;
    int desk_w = 0, desk_h = 0;

    SDL_DisplayMode mode;
    if (SDL_GetDesktopDisplayMode(0, &mode) == 0 && mode.w > 0 && mode.h > 0) {
        desk_w = mode.w;
        desk_h = mode.h;
    } else {
        SDL_Rect usable;
        if (SDL_GetDisplayUsableBounds(0, &usable) == 0) {
            desk_w = usable.w;
            desk_h = usable.h;
        }
    }
    if (desk_w > 0 && desk_h > 0) {
        int max_h = desk_h * 90 / 100;
        int max_w = desk_w - 20;
        int h_by_w = max_w * 4 / 3;           /* height limited by width */
        if (h_by_w < max_h)
            max_h = h_by_w;
        win_h = max_h;
    }
    int win_w = win_h * 3 / 4;

    game->window = SDL_CreateWindow("Galaxian",
                                   SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                   win_w, win_h,
                                   SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if (!game->window) {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return false;
    }

    /* If the window manager clamped the window, restore the 3:4 shape */
    int aw = 0, ah = 0;

    SDL_GetWindowSize(game->window, &aw, &ah);
    SDL_SetWindowSize(game->window, win_w, win_h);
    SDL_GetWindowSize(game->window, &aw, &ah);

    if (aw > 0 && ah > 0 && aw * 4 != ah * 3) {
        int fit_h = ah;
        int fit_w = fit_h * 3 / 4;
        if (fit_w > aw) {
            fit_w = aw;
            fit_h = fit_w * 4 / 3;
        }
        SDL_SetWindowSize(game->window, fit_w, fit_h);
        SDL_GetWindowSize(game->window, &aw, &ah);
    }
    fprintf(stderr, "Galaxian window: %dx%d (desktop %dx%d)\n",
            aw, ah, desk_w, desk_h);

    game->renderer = SDL_CreateRenderer(game->window, -1, SDL_RENDERER_ACCELERATED);
    if (!game->renderer)
        game->renderer = SDL_CreateRenderer(game->window, -1, SDL_RENDERER_SOFTWARE);
    if (!game->renderer) {
        fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(game->window);
        SDL_Quit();
        return false;
    }

    SDL_SetRenderDrawBlendMode(game->renderer, SDL_BLENDMODE_BLEND);

    game->target = SDL_CreateTexture(game->renderer, SDL_PIXELFORMAT_ARGB8888,
                                     SDL_TEXTUREACCESS_TARGET,
                                     SCREEN_WIDTH, SCREEN_HEIGHT);
    if (!game->target) {
        fprintf(stderr, "SDL_CreateTexture failed: %s\n", SDL_GetError());
        SDL_DestroyRenderer(game->renderer);
        SDL_DestroyWindow(game->window);
        SDL_Quit();
        return false;
    }
    SDL_SetTextureBlendMode(game->target, SDL_BLENDMODE_NONE);

    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = SAMPLE_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 1;
    want.samples = 512;
    want.callback = audio_callback;
    want.userdata = game;
    game->audio = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (game->audio)
        SDL_PauseAudioDevice(game->audio, 0);

    game->running = true;
    enter_attract(game);
    return true;
}

void handleEvents(Game *game)
{
    SDL_Event event;

    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_QUIT) {
            game->running = false;
        } else if (event.type == SDL_WINDOWEVENT &&
                   event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED &&
                   !game->fullscreen) {
            /* Keep the 3:4 aspect when the window is resized */
            int ww = event.window.data1;
            int wh = event.window.data2;
            if (ww > 0 && wh > 0 && abs(ww * 4 - wh * 3) > 4) {
                int h = wh;
                int w = h * 3 / 4;
                if (w > ww) {
                    w = ww;
                    h = w * 4 / 3;
                }
                SDL_SetWindowSize(game->window, w, h);
            }
        } else if (event.type == SDL_KEYDOWN && event.key.repeat == 0) {
            SDL_Scancode sc = event.key.keysym.scancode;

            if (sc == SDL_SCANCODE_F11) {
                game->fullscreen = !game->fullscreen;
                SDL_SetWindowFullscreen(game->window,
                    game->fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
            } else if (sc == SDL_SCANCODE_ESCAPE) {
                game->running = false;
            } else if (game->mode == MODE_ATTRACT) {
                if ((sc == SDL_SCANCODE_SPACE || sc == SDL_SCANCODE_RETURN) &&
                    !game->starting) {
                    game->starting = true;
                    game->mode_timer = SDL_GetTicks();
                }
            } else if (game->mode == MODE_PLAY) {
                if (sc == SDL_SCANCODE_SPACE && game->player_alive &&
                    !game->player_exploding &&
                    !any_player_bullet_active(game)) {
                    spawn_player_bullet(game);
                    play_sound(game, 1, 0.0f, 0.0f, 0.13f, 0.5f);
                }
            } else if (game->mode == MODE_GAMEOVER) {
                if (sc == SDL_SCANCODE_SPACE || sc == SDL_SCANCODE_RETURN)
                    enter_attract(game);
            }
        }
    }
}

void updateGame(Game *game)
{
    static Uint32 last = 0;
    Uint32 now = SDL_GetTicks();
    float dt = last ? (now - last) / 1000.0f : 1.0f / 60.0f;
    if (dt > 0.05f)
        dt = 0.05f;
    last = now;

    if (game->mode == MODE_GAMEOVER && now - game->mode_timer > GAMEOVER_TIME)
        enter_attract(game);

    /* Let the title spin out before the game begins */
    if (game->mode == MODE_ATTRACT && game->starting &&
        now - game->mode_timer >= TITLE_OUT_TIME)
        start_game(game);

    bool demo = game->mode != MODE_PLAY;

    /* Background swarm hum only while actually playing, after the intro tune */
    game->swarm_on = game->mode == MODE_PLAY && game->alien_count > 0 &&
                     !intro_playing;
    int tones = game->alien_count;
    if (tones > 3)
        tones = 3;
    game->swarm_tones = tones;

    /* Tempo rises as the swarm is thinned out */
    float cleared = 1.0f - (float)game->alien_count / 46.0f;
    if (cleared < 0.0f)
        cleared = 0.0f;
    game->swarm_rate = 0.45f + cleared * 2.5f;

    update_formation(game, dt);
    update_dives(game, dt, now, demo);
    update_siren(game);
    update_bullets(game, dt, now, demo);
    update_explosions(game, now);
    update_melody(game, now);

    if (demo)
        update_demo_player(game, dt, now);
    else
        update_player(game, dt);

    if (game->mode == MODE_PLAY)
        check_player_hits(game, now);

    if (game->mode == MODE_PLAY && game->player_exploding &&
        now - game->player_explode_start > PLAYER_EXPLOSION_TIME) {
        game->player_exploding = false;
        if (game->lives > 0) {
            reset_player(game);
        } else {
            game->mode = MODE_GAMEOVER;
            game->mode_timer = now;
            game->player_alive = false;
        }
    }

    check_wave(game);
}

/* ------------------------------------------------------------------------- */
/*  Rendering                                                                */
/* ------------------------------------------------------------------------- */

static void draw_bitmap(SDL_Renderer *r, const char *const *rows, int w, int h,
                        float x, float y, int px,
                        SDL_Color body, SDL_Color hi, SDL_Color accent)
{
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w && rows[j][i]; i++) {
            char c = rows[j][i];
            SDL_Color col;
            if (c == '#')
                col = body;
            else if (c == '+')
                col = hi;
            else if (c == '.')
                col = accent;
            else
                continue;
            SDL_SetRenderDrawColor(r, col.r, col.g, col.b, 255);
            SDL_Rect p = { (int)x + i * px, (int)y + j * px, px, px };
            SDL_RenderFillRect(r, &p);
        }
    }
}

static void draw_alien(SDL_Renderer *r, const Alien *a, Uint32 now)
{
    SDL_Color body, hi, accent;

    switch (a->type) {
    case ALIEN_BLUE:
        body = (SDL_Color){ 0, 170, 190, 255 };
        hi = (SDL_Color){ 230, 40, 40, 255 };
        accent = (SDL_Color){ 30, 30, 220, 255 };
        break;
    case ALIEN_PURPLE:
        body = (SDL_Color){ 150, 20, 230, 255 };
        hi = (SDL_Color){ 230, 10, 20, 255 };
        accent = (SDL_Color){ 20, 20, 220, 255 };
        break;
    case ALIEN_RED:
        body = (SDL_Color){ 235, 20, 20, 255 };
        hi = (SDL_Color){ 235, 220, 20, 255 };
        accent = (SDL_Color){ 20, 100, 230, 255 };
        break;
    default:
        body = (SDL_Color){ 235, 235, 20, 255 };
        hi = (SDL_Color){ 220, 90, 10, 255 };
        accent = (SDL_Color){ 20, 20, 220, 255 };
        break;
    }

    const char *const *sprite;
    int w = 13, h = 8;
    float y = a->y;

    if (a->type == ALIEN_FLAGSHIP) {
        sprite = SPRITE_FLAGSHIP_A;
        w = 11;
        h = 11;
        y = a->y - 6.0f; /* centre the taller art on the hitbox */
    } else {
        /* Wing-flap animation cycles through the three ROM frames */
        static const char *const *const frames[] = {
            SPRITE_ESCORT_A, SPRITE_ESCORT_B, SPRITE_ESCORT_C, SPRITE_ESCORT_B,
        };
        sprite = frames[(now / 180) % 4];
    }

    draw_bitmap(r, sprite, w, h, a->x - (a->type == ALIEN_FLAGSHIP ? 0.0f : 4.0f), y, 4, body, hi, accent);
}

static void draw_explosion(SDL_Renderer *r, const Explosion *e, Uint32 now)
{
    Uint32 dur = e->big ? PLAYER_EXPLOSION_TIME : EXPLOSION_TIME;
    Uint32 elapsed = now - e->start;
    if (elapsed >= dur)
        return;

    float t = (float)elapsed / dur;
    float radius = (e->big ? 12.0f : 5.0f) + (e->big ? 70.0f : 28.0f) * t;
    int fragments = e->big ? 14 : 8;
    int size = (int)((1.0f - t) * (e->big ? 10.0f : 5.0f)) + 1;

    for (int i = 0; i < fragments; i++) {
        float ang = i * (2 * PI / fragments) + t * 3.0f;
        float fx = e->x + cosf(ang) * radius;
        float fy = e->y + sinf(ang) * radius * 0.7f;
        int g = (int)(255 * (1.0f - t));
        SDL_SetRenderDrawColor(r, 255, g, g / 2, 255);
        SDL_Rect p = { (int)fx, (int)fy, size, size };
        SDL_RenderFillRect(r, &p);
    }
}

static void draw_player_ship(SDL_Renderer *r, float x, float y, SDL_Color color, int scale)
{
    SDL_Color hi = { 200, 200, 220, 255 };   /* white wings */
    SDL_Color accent = { 224, 0, 0, 255 };   /* red nose */
    draw_bitmap(r, SPRITE_PLAYER, 13, 16, x, y, scale, color, hi, accent);
}

/* ------------------------------------------------------------------------- */
/*  5x7 bitmap font for on-screen text                                        */
/* ------------------------------------------------------------------------- */

typedef struct {
    char ch;
    unsigned char rows[7];
} Glyph;

static const Glyph FONT[] = {
    { 'A', { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } },
    { 'B', { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E } },
    { 'C', { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E } },
    { 'D', { 0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E } },
    { 'E', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F } },
    { 'F', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 } },
    { 'G', { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F } },
    { 'H', { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } },
    { 'I', { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x1F } },
    { 'J', { 0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C } },
    { 'K', { 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 } },
    { 'L', { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F } },
    { 'M', { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 } },
    { 'N', { 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11 } },
    { 'O', { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } },
    { 'P', { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 } },
    { 'Q', { 0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D } },
    { 'R', { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 } },
    { 'S', { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E } },
    { 'T', { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 } },
    { 'U', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } },
    { 'V', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04 } },
    { 'W', { 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A } },
    { 'X', { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 } },
    { 'Y', { 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04 } },
    { 'Z', { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F } },
    { '0', { 0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E } },
    { '1', { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E } },
    { '2', { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F } },
    { '3', { 0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E } },
    { '4', { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 } },
    { '5', { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E } },
    { '6', { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E } },
    { '7', { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 } },
    { '8', { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E } },
    { '9', { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C } },
    { '-', { 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 } },
    { ':', { 0x00, 0x04, 0x04, 0x00, 0x04, 0x04, 0x00 } },
    { '!', { 0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04 } },
    { '.', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0x04 } },
};

static const unsigned char *glyph_rows(char ch)
{
    for (size_t i = 0; i < sizeof FONT / sizeof FONT[0]; i++)
        if (FONT[i].ch == ch)
            return FONT[i].rows;
    return NULL;
}

static int text_width(const char *text, int scale)
{
    int n = (int)strlen(text);
    return n > 0 ? (n * 6 - 1) * scale : 0;
}

static void draw_text(SDL_Renderer *r, const char *text, int x, int y,
                      int scale, SDL_Color color)
{
    SDL_SetRenderDrawColor(r, color.r, color.g, color.b, 255);

    for (; *text; text++) {
        const unsigned char *rows = glyph_rows(*text);
        if (rows) {
            for (int j = 0; j < 7; j++) {
                for (int i = 0; i < 5; i++) {
                    if (rows[j] & (1 << (4 - i))) {
                        SDL_Rect p = { x + i * scale, y + j * scale, scale, scale };
                        SDL_RenderFillRect(r, &p);
                    }
                }
            }
        }
        x += 6 * scale;
    }
}

static void draw_text_centered(SDL_Renderer *r, const char *text, int y,
                               int scale, SDL_Color color)
{
    draw_text(r, text, (SCREEN_WIDTH - text_width(text, scale)) / 2, y,
              scale, color);
}

/* Draws text whose pixels spiral in from a ring around the centre.
 * t = 1 means fully assembled. */
static void draw_text_spiral(SDL_Renderer *r, const char *text, int y, int scale,
                             SDL_Color color, float t)
{
    int x0 = (SCREEN_WIDTH - text_width(text, scale)) / 2;
    int index = 0;

    SDL_SetRenderDrawColor(r, color.r, color.g, color.b, 255);

    for (const char *p = text; *p; p++, x0 += 6 * scale) {
        const unsigned char *rows = glyph_rows(*p);
        if (!rows)
            continue;
        for (int j = 0; j < 7; j++) {
            for (int i = 0; i < 5; i++) {
                if (!(rows[j] & (1 << (4 - i))))
                    continue;
                float angle = index * 2.39996f; /* golden angle spreads them out */
                float radius = (200.0f + (index % 10) * 26.0f) * (1.0f - t);
                float px = x0 + i * scale + radius * cosf(angle + t * 5.0f);
                float py = y + j * scale + radius * sinf(angle + t * 5.0f);
                SDL_Rect q = { (int)px, (int)py, scale, scale };
                SDL_RenderFillRect(r, &q);
                index++;
            }
        }
    }
}

void renderGame(Game *game)
{
    SDL_Renderer *r = game->renderer;
    Uint32 now = SDL_GetTicks();

    /* Draw the whole game at its native low resolution */
    SDL_SetRenderTarget(r, game->target);
    SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
    SDL_RenderClear(r);

    /* Static starfield */
    SDL_SetRenderDrawColor(r, 70, 70, 70, 255);
    for (int i = 0; i < 60; i++) {
        SDL_Rect star = { (i * 97) % SCREEN_WIDTH, (i * 53) % SCREEN_HEIGHT, 2, 2 };
        SDL_RenderFillRect(r, &star);
    }

    /* Aliens */
    for (int i = 0; i < MAX_ALIENS; i++)
        if (game->aliens[i].active)
            draw_alien(r, &game->aliens[i], now);

    /* Player ship (blinks while invulnerable in play) */
    bool blink = game->mode == MODE_PLAY && now < game->invuln_until &&
                 ((now / 100) % 2) == 1;
    if (game->player_alive && !blink) {
        SDL_Color ship = { 0, 195, 217, 255 };
        draw_player_ship(r, game->player_x, PLAYER_Y, ship, 4);
    }

    /* Bullets */
    SDL_SetRenderDrawColor(r, 255, 255, 255, 255);
    for (int i = 0; i < MAX_BULLETS; i++) {
        Bullet *b = &game->bullets[i];
        if (b->active) {
            SDL_Rect p = { (int)b->x, (int)b->y, BULLET_W, BULLET_H };
            SDL_RenderFillRect(r, &p);
        }
    }
    SDL_SetRenderDrawColor(r, 255, 60, 60, 255);
    for (int i = 0; i < MAX_ENEMY_BULLETS; i++) {
        Bullet *b = &game->enemy_bullets[i];
        if (b->active) {
            SDL_Rect p = { (int)b->x, (int)b->y, BULLET_W, BULLET_H };
            SDL_RenderFillRect(r, &p);
        }
    }

    /* Explosions */
    for (int i = 0; i < MAX_EXPLOSIONS; i++)
        if (game->explosions[i].active)
            draw_explosion(r, &game->explosions[i], now);

    /* On-screen text */
    char buf[64];
    bool blink_on = ((now / 500) % 2) == 0;
    SDL_Color white = { 235, 235, 235, 255 };

    if (game->mode == MODE_ATTRACT) {
        SDL_Color yellow = { 255, 225, 80, 255 };

        /* Title spirals in; when starting, it spirals back out */
        float t;
        if (game->starting) {
            t = 1.0f - (float)(now - game->mode_timer) / TITLE_OUT_TIME;
        } else {
            t = (float)(now - game->title_anim) / GAMEOVER_ANIM_TIME;
        }
        if (t < 0.0f)
            t = 0.0f;
        if (t > 1.0f)
            t = 1.0f;
        float ease = t * t * (3.0f - 2.0f * t);

        draw_text_spiral(r, "GALAXIAN", 420, 5, yellow, ease);
        if (t >= 1.0f && blink_on)
            draw_text_centered(r, "PRESS SPACE TO START", 530, 2, white);
    } else if (game->mode == MODE_PLAY) {
        snprintf(buf, sizeof buf, "SCORE %d", game->score);
        draw_text(r, buf, 8, 8, 2, white);
        snprintf(buf, sizeof buf, "LIVES %d", game->lives);
        draw_text(r, buf, SCREEN_WIDTH - text_width(buf, 2) - 8, 8, 2, white);
        snprintf(buf, sizeof buf, "WAVE %d", game->wave);
        draw_text(r, buf, (SCREEN_WIDTH - text_width(buf, 2)) / 2, 8, 2, white);

        /* Spare ships, arcade style, bottom-left */
        SDL_Color icon = { 0, 170, 190, 255 };
        for (int i = 0; i < game->lives - 1 && i < 8; i++)
            draw_player_ship(r, 8.0f + i * 16.0f, SCREEN_HEIGHT - 16.0f, icon, 1);
    } else {
        SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        SDL_Rect dim = { 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT };
        SDL_RenderFillRect(r, &dim);

        SDL_Color red = { 255, 60, 60, 255 };
        Uint32 elapsed = now - game->mode_timer;
        float t = (float)elapsed / GAMEOVER_ANIM_TIME;
        if (t > 1.0f)
            t = 1.0f;
        float ease = t * t * (3.0f - 2.0f * t);

        draw_text_spiral(r, "GAME OVER", 400, 5, red, ease);

        if (t >= 1.0f) {
            snprintf(buf, sizeof buf, "SCORE %d", game->score);
            draw_text_centered(r, buf, 500, 2, white);
            if (blink_on)
                draw_text_centered(r, "PRESS SPACE", 560, 2, white);
        }
    }

    SDL_SetRenderTarget(r, NULL);

    /* Scale the frame up to the window, keeping 4:3 (letterboxed) */
    int out_w = 0, out_h = 0;
    SDL_GetRendererOutputSize(r, &out_w, &out_h);
    int dst_w = out_w;
    int dst_h = dst_w * SCREEN_HEIGHT / SCREEN_WIDTH;
    if (dst_h > out_h) {
        dst_h = out_h;
        dst_w = dst_h * SCREEN_WIDTH / SCREEN_HEIGHT;
    }
    SDL_Rect dst = { (out_w - dst_w) / 2, (out_h - dst_h) / 2, dst_w, dst_h };

    SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
    SDL_RenderClear(r);
    SDL_RenderCopy(r, game->target, NULL, &dst);
    SDL_RenderPresent(r);

    /* Status text in the window title (no font dependency yet) */
    char title[128];
    if (game->mode == MODE_ATTRACT)
        snprintf(title, sizeof title, "Galaxian  -  press Space to start");
    else if (game->mode == MODE_PLAY)
        snprintf(title, sizeof title, "Galaxian  Score: %d  Lives: %d  Wave: %d",
                 game->score, game->lives, game->wave);
    else
        snprintf(title, sizeof title, "Galaxian  GAME OVER  Score: %d", game->score);
    SDL_SetWindowTitle(game->window, title);
}

void cleanupGame(Game *game)
{
    if (game->audio)
        SDL_CloseAudioDevice(game->audio);
    if (game->target)
        SDL_DestroyTexture(game->target);
    if (game->renderer)
        SDL_DestroyRenderer(game->renderer);
    if (game->window)
        SDL_DestroyWindow(game->window);
    SDL_Quit();
}
