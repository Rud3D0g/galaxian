#include "galaxian.h"
#include "sprites.h"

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
#define ATTRACT_DEMO_TIME 12000
#define ATTRACT_TABLE_TIME 6000
#define INVULN_TIME 2000

/* ------------------------------------------------------------------------- */
/*  Pixel-art sprites (1 char = one square pixel, drawn at 2x)                */
/* ------------------------------------------------------------------------- */

static const int FLAGSHIP_VALUES[3] = { 150, 200, 300 };

/* ------------------------------------------------------------------------- */
/*  Small helpers                                                            */
/* ------------------------------------------------------------------------- */

static bool rects_overlap(float fAx, float fAy, float fAw, float fAh,
                          float fBx, float fBy, float fBw, float fBh)
{
    return fAx < fBx + fBw && fAx + fAw > fBx && fAy < fBy + fBh && fAy + fAh > fBy;
}

static int row_count(int iRow)
{
    static const int counts[] = { 2, 6, 8, 10, 10, 10 };
    return counts[iRow];
}

static AlienType row_type(int iRow)
{
    static const AlienType types[] = { ALIEN_FLAGSHIP, ALIEN_RED, ALIEN_PURPLE,
                                       ALIEN_BLUE, ALIEN_BLUE, ALIEN_BLUE };
    return types[iRow];
}

static float slot_x(const Game *pGame, int iRow, int iCol)
{
    int iN = row_count(iRow);
    return pGame->fFormationX + (iCol - (iN - 1) / 2.0f) * SLOT_W;
}

static float slot_y(int iRow)
{
    return FORMATION_Y + iRow * SLOT_H;
}

static bool any_player_bullet_active(const Game *pGame)
{
    for (int iI = 0; iI < MAX_BULLETS; iI++)
        if (pGame->aBullets[iI].bActive)
            return true;
    return false;
}

/* ------------------------------------------------------------------------- */
/*  Sound: tiny square/noise synth in the spirit of Galaxian's analog voices  */
/* ------------------------------------------------------------------------- */

static void audio_callback(void *pUserdata, Uint8 *pStream, int iLen)
{
    Game *pGame = pUserdata;
    Sint16 *pOut = (Sint16 *)pStream;
    int iSamples = iLen / (int)sizeof(Sint16);

    SDL_memset(pStream, 0, iLen);

    for (int iI = 0; iI < iSamples; iI++) {
        int iMix = 0;

        for (int iV = 0; iV < MAX_VOICES; iV++) {
            Voice *pVoice = &pGame->aVoices[iV];
            if (!pVoice->bActive)
                continue;

            float fT = pVoice->fElapsed / pVoice->fDuration;
            if (fT >= 1.0f) {
                pVoice->bActive = false;
                continue;
            }

            float fFreq = pVoice->fFreq + (pVoice->fFreqEnd - pVoice->fFreq) * fT;
            pVoice->fPhase += fFreq / SAMPLE_RATE;
            if (pVoice->fPhase >= 1.0f)
                pVoice->fPhase -= 1.0f;

            float fSample;
            if (pVoice->iType == 1) {
                pVoice->iNoiseState = pVoice->iNoiseState * 1664525u + 1013904223u;
                fSample = ((pVoice->iNoiseState >> 15) & 1) ? 0.6f : -0.6f;
            } else {
                fSample = pVoice->fPhase < 0.5f ? 0.5f : -0.5f;
            }

            /* Short attack ramp avoids clicks, then either sustain or decay */
            float fAttack = pVoice->fElapsed / 0.004f;
            if (fAttack > 1.0f)
                fAttack = 1.0f;
            float fEnv = fAttack;
            if (!pVoice->bSustain) {
                float fDecay = 1.0f - fT;
                if (fDecay < 0.0f)
                    fDecay = 0.0f;
                fEnv *= fDecay * fDecay;
            }

            iMix += (int)(fSample * fEnv * pVoice->fVolume * 12000.0f);
            pVoice->fElapsed += 1.0f / SAMPLE_RATE;
        }

        /* Continuous swarm hum: three detuned square tones swept by a shared
         * LFO, modelled on Galaxian's 555-based background sound. */
        if (pGame->bSwarmOn) {
            static const float afHumBase[3] = { 138.7f, 189.8f, 267.2f };
            static const float afHumRatio[3] = { 1.83f, 1.89f, 1.97f };
            float fCv = 0.5f + 0.5f * sinf(pGame->fSwarmLfo);

            for (int iK = 0; iK < pGame->iSwarmTones && iK < 3; iK++) {
                float fTone = afHumBase[iK] * (1.0f + (afHumRatio[iK] - 1.0f) * fCv);
                pGame->afSwarmPhase[iK] += fTone / SAMPLE_RATE;
                if (pGame->afSwarmPhase[iK] >= 1.0f)
                    pGame->afSwarmPhase[iK] -= 1.0f;
                iMix += pGame->afSwarmPhase[iK] < 0.5f ? 300 : -300;
            }

            pGame->fSwarmLfo += 2.0f * PI * pGame->fSwarmRate / SAMPLE_RATE;
            if (pGame->fSwarmLfo > 2.0f * PI)
                pGame->fSwarmLfo -= 2.0f * PI;
        }

        if (iMix > 32767)
            iMix = 32767;
        if (iMix < -32768)
            iMix = -32768;
        pOut[iI] = (Sint16)iMix;
    }
}

static void play_sound(Game *pGame, int iType, float fFreq, float fFreqEnd,
                       float fDuration, float fVolume)
{
    if (!pGame->iAudio || pGame->eMode != MODE_PLAY)
        return;

    SDL_LockAudioDevice(pGame->iAudio);
    for (int iI = 2; iI < MAX_VOICES; iI++) {   /* 0 = melody, 1 = dive siren */
        Voice *pVoice = &pGame->aVoices[iI];
        if (!pVoice->bActive) {
            pVoice->bActive = true;
            pVoice->bSustain = false;
            pVoice->fPhase = 0;
            pVoice->fFreq = fFreq;
            pVoice->fFreqEnd = fFreqEnd;
            pVoice->fDuration = fDuration;
            pVoice->fElapsed = 0;
            pVoice->fVolume = fVolume;
            pVoice->iType = iType;
            pVoice->iNoiseState = (Uint32)SDL_GetTicks() * 2654435761u + iI * 7919u;
            break;
        }
    }
    SDL_UnlockAudioDevice(pGame->iAudio);
}

/* Note sequences extracted from the Galaxian program ROM (Scott Tunstall's
 * annotated disassembly): pitch table @ $17A9, duration table @ $17C8.
 * Hardware pitch: f = 1.536 MHz / (256 - pitch) / 8. */
typedef struct {
    Uint16 iFreq;
    Uint8 iFrames;
} Note;

static const Note SOUND_GAME_START[] = {
    { 4000, 1 }, { 3765, 1 }, { 3368, 1 }, { 3000, 1 }, { 2667, 1 }, { 2526, 1 },
    { 2233, 1 }, { 2000, 1 }, { 1882, 1 }, { 1684, 1 }, { 1500, 1 }, { 750, 4 },
    { 1000, 4 }, { 750, 4 }, { 1000, 4 }, { 1263, 4 }, { 1000, 4 }, { 1263, 4 },
    { 1500, 4 }, { 1263, 4 }, { 1500, 4 }, { 2000, 8 }, { 0, 8 }, { 750, 4 },
    { 1000, 4 }, { 750, 4 }, { 1000, 4 }, { 1263, 4 }, { 1000, 4 }, { 1263, 4 },
    { 1500, 4 }, { 1263, 4 }, { 1500, 4 }, { 2000, 8 }, { 0, 8 }, { 1263, 4 },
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
    { 1123, 1 }, { 1263, 1 }, { 1333, 1 }, { 1500, 1 }, { 1587, 1 }, { 0, 2 },
    { 1500, 1 }, { 1333, 1 }, { 1263, 1 }, { 1123, 1 }, { 1000, 1 }, { 1123, 1 },
    { 1333, 1 }, { 1500, 1 }, { 1684, 1 }, { 1882, 1 }, { 2000, 1 }, { 2110, 1 },
    { 0, 2 }, { 2000, 1 }, { 1882, 1 }, { 1684, 1 }, { 1500, 1 }, { 1684, 1 },
    { 2000, 1 }, { 2233, 1 }, { 2526, 1 }, { 2667, 1 }, { 3000, 1 }, { 3200, 1 },
    { 0, 2 }, { 3000, 1 }, { 2667, 1 }, { 2526, 1 }, { 2233, 1 }, { 2000, 1 },
    { 2233, 1 }, { 2667, 1 }, { 3000, 1 }, { 3368, 1 }, { 3765, 1 }, { 4000, 1 },
    { 4267, 1 }, { 3556, 2 },
};
#define SOUND_FLAGSHIP_DEATH_COUNT ((int)(sizeof SOUND_FLAGSHIP_DEATH / sizeof SOUND_FLAGSHIP_DEATH[0]))

static const Note *melody_notes;
static int iMelodyCount;
static int iMelodyIndex;
static Uint32 iMelodyNext;
static float fMelodyVolume;
static bool bIntroPlaying;

static void play_sequence(const Note *pNotes, int iCount, float fVolume)
{
    melody_notes = pNotes;
    iMelodyCount = iCount;
    iMelodyIndex = 0;
    iMelodyNext = SDL_GetTicks();
    fMelodyVolume = fVolume;
}

static void update_melody(Game *pGame, Uint32 iNow)
{
    if (!melody_notes || iNow < iMelodyNext)
        return;

    if (pGame->eMode != MODE_PLAY || iMelodyIndex >= iMelodyCount) {
        melody_notes = NULL;
        bIntroPlaying = false;
        if (pGame->iAudio) {
            SDL_LockAudioDevice(pGame->iAudio);
            pGame->aVoices[0].bActive = false;
            SDL_UnlockAudioDevice(pGame->iAudio);
        }
        return;
    }

    const Note *pNote = &melody_notes[iMelodyIndex++];
    float fDur = pNote->iFrames / 60.6f;

    /* Pitch value 255 is ultrasonic on the real hardware: a rest */
    if (pNote->iFreq == 0) {
        if (pGame->iAudio) {
            SDL_LockAudioDevice(pGame->iAudio);
            pGame->aVoices[0].bActive = false;
            SDL_UnlockAudioDevice(pGame->iAudio);
        }
        iMelodyNext = iNow + (Uint32)(fDur * 1000.0f);
        return;
    }

    if (pGame->iAudio) {
        SDL_LockAudioDevice(pGame->iAudio);
        Voice *pVoice = &pGame->aVoices[0];
        if (!pVoice->bActive) {
            pVoice->bActive = true;
            pVoice->bSustain = true;
            pVoice->fPhase = 0;
            pVoice->fElapsed = 0;
            pVoice->fDuration = 1.0e9f;
            pVoice->iType = 0;
        }
        pVoice->fFreq = (float)pNote->iFreq / MELODY_OCTAVE_DIV;
        pVoice->fFreqEnd = (float)pNote->iFreq / MELODY_OCTAVE_DIV;
        pVoice->fVolume = fMelodyVolume;
        SDL_UnlockAudioDevice(pGame->iAudio);
    }

    iMelodyNext = iNow + (Uint32)(fDur * 1000.0f);
}

/* Continuous siren: dive pitch follows the lowest diving alien; during the
 * game-over animation it swoops down as the letters spiral into place. */
static void update_siren(Game *pGame)
{
    if (!pGame->iAudio)
        return;

    bool bOn = false;
    bool bNoiseOn = false;
    float fFreq = 0.0f;
    float fVol = 0.0f;
    float fNoiseVol = 0.0f;

    if (pGame->eMode == MODE_PLAY) {
        float fProgress = -1.0f;
        if (!bIntroPlaying) {
            for (int iI = 0; iI < MAX_ALIENS; iI++) {
                const Alien *pAlien = &pGame->aAliens[iI];
                if (pAlien->bActive && pAlien->bDiving && pAlien->fDiveT > fProgress)
                    fProgress = pAlien->fDiveT;
            }
        }
        if (fProgress >= 0.0f) {
            if (fProgress > 1.0f)
                fProgress = 1.0f;
            bOn = true;
            fVol = 0.06f;
            fFreq = 900.0f - 600.0f * fProgress;
        }
    } else if (pGame->eMode == MODE_GAMEOVER) {
        Uint32 iElapsed = SDL_GetTicks() - pGame->iModeTimer;
        if (iElapsed < GAMEOVER_ANIM_TIME) {
            /* Descending explosion while the letters fly in */
            float fT = (float)iElapsed / GAMEOVER_ANIM_TIME;
            bOn = true;
            bNoiseOn = true;
            fFreq = 1500.0f - 1200.0f * fT;
            fVol = 0.10f;
            fNoiseVol = 0.18f * (1.0f - 0.4f * fT);
        } else if (iElapsed < GAMEOVER_ANIM_TIME + 900) {
            /* Keep falling and fade out once the words are assembled */
            float fT = (float)(iElapsed - GAMEOVER_ANIM_TIME) / 900.0f;
            bOn = true;
            bNoiseOn = true;
            fFreq = 300.0f - 240.0f * fT;
            fVol = 0.10f * (1.0f - fT);
            fNoiseVol = 0.108f * (1.0f - fT);
        }
    } else if (pGame->eMode == MODE_ATTRACT) {
        Uint32 iNow = SDL_GetTicks();
        if (pGame->bStarting) {
            /* Title spirals out */
            float fT = (float)(iNow - pGame->iModeTimer) / TITLE_OUT_TIME;
            if (fT < 1.0f) {
                bOn = true;
                bNoiseOn = true;
                fFreq = 1500.0f - 1300.0f * fT;
                fVol = 0.07f * (1.0f - 0.5f * fT);
                fNoiseVol = 0.05f * (1.0f - fT);
            }
        } else {
            /* Title spirals in */
            Uint32 iElapsed = iNow - pGame->iTitleAnim;
            if (iElapsed < (Uint32)GAMEOVER_ANIM_TIME) {
                float fT = (float)iElapsed / GAMEOVER_ANIM_TIME;
                bOn = true;
                bNoiseOn = true;
                fFreq = 200.0f + 1400.0f * fT;
                fVol = 0.06f;
                fNoiseVol = 0.04f * (1.0f - fT);
            }
        }
    }

    SDL_LockAudioDevice(pGame->iAudio);

    Voice *pVoice = &pGame->aVoices[1];
    if (!bOn) {
        pVoice->bActive = false;
    } else {
        if (!pVoice->bActive) {
            pVoice->bActive = true;
            pVoice->fPhase = 0;
            pVoice->fElapsed = 0;
            pVoice->fDuration = 1.0e9f;
            pVoice->iType = 0;
            pVoice->bSustain = true;
        }
        pVoice->fFreq = fFreq;
        pVoice->fFreqEnd = fFreq;
        pVoice->fVolume = fVol;
    }

    Voice *pNoise = &pGame->aVoices[2];
    if (!bNoiseOn) {
        pNoise->bActive = false;
    } else {
        if (!pNoise->bActive) {
            pNoise->bActive = true;
            pNoise->fPhase = 0;
            pNoise->fElapsed = 0;
            pNoise->fDuration = 1.0e9f;
            pNoise->iType = 1;
            pNoise->bSustain = true;
            pNoise->iNoiseState = (Uint32)SDL_GetTicks() * 2654435761u;
        }
        pNoise->fVolume = fNoiseVol;
    }

    SDL_UnlockAudioDevice(pGame->iAudio);
}

/* ------------------------------------------------------------------------- */
/*  Explosions                                                               */
/* ------------------------------------------------------------------------- */

static void spawn_explosion(Game *pGame, float fX, float fY, bool bBig)
{
    for (int iI = 0; iI < MAX_EXPLOSIONS; iI++) {
        Explosion *pExplosion = &pGame->aExplosions[iI];
        if (!pExplosion->bActive) {
            pExplosion->fX = fX;
            pExplosion->fY = fY;
            pExplosion->iStart = SDL_GetTicks();
            pExplosion->bActive = true;
            pExplosion->bBig = bBig;
            return;
        }
    }
}

static void update_explosions(Game *pGame, Uint32 iNow)
{
    for (int iI = 0; iI < MAX_EXPLOSIONS; iI++) {
        Explosion *pExplosion = &pGame->aExplosions[iI];
        if (!pExplosion->bActive)
            continue;
        Uint32 iDur = pExplosion->bBig ? PLAYER_EXPLOSION_TIME : EXPLOSION_TIME;
        if (iNow - pExplosion->iStart >= iDur)
            pExplosion->bActive = false;
    }
}

/* ------------------------------------------------------------------------- */
/*  Bullets                                                                  */
/* ------------------------------------------------------------------------- */

static void spawn_player_bullet(Game *pGame)
{
    for (int iI = 0; iI < MAX_BULLETS; iI++) {
        Bullet *pBullet = &pGame->aBullets[iI];
        if (!pBullet->bActive) {
            pBullet->fX = pGame->fPlayerX + PLAYER_W / 2.0f - BULLET_W / 2.0f;
            pBullet->fY = PLAYER_Y - BULLET_H;
            pBullet->fVx = 0;
            pBullet->fVy = -PLAYER_BULLET_SPEED;
            pBullet->bActive = true;
            pBullet->bEnemy = false;
            return;
        }
    }
}

static void spawn_enemy_bullet(Game *pGame, float fX, float fY)
{
    for (int iI = 0; iI < MAX_ENEMY_BULLETS; iI++) {
        Bullet *pBullet = &pGame->aEnemyBullets[iI];
        if (!pBullet->bActive) {
            pBullet->fX = fX;
            pBullet->fY = fY;
            pBullet->fVx = 0;
            pBullet->fVy = ENEMY_BULLET_SPEED; /* always straight down */
            pBullet->bActive = true;
            pBullet->bEnemy = true;
            return;
        }
    }
}

/* ------------------------------------------------------------------------- */
/*  Game state setup                                                         */
/* ------------------------------------------------------------------------- */

static void init_starfield(Game *pGame)
{
    static const SDL_Color star_colors[] = {
        { 255, 255, 255, 255 }, /* white */
        { 120, 160, 255, 255 }, /* blue */
        { 255, 110, 110, 255 }, /* red */
        { 255, 225, 110, 255 }, /* yellow */
    };

    for (int iI = 0; iI < MAX_STARS; iI++) {
        Star *pStar = &pGame->aStars[iI];
        pStar->fX = (float)(rand() % SCREEN_WIDTH);
        pStar->fY = (float)(rand() % SCREEN_HEIGHT);
        pStar->fSpeed = 6.0f + (float)(rand() % 20);
        pStar->iSize = 1 + rand() % 3;
        pStar->color = star_colors[rand() % 4];
    }
}

static void update_starfield(Game *pGame, float fDt)
{
    for (int iI = 0; iI < MAX_STARS; iI++) {
        Star *pStar = &pGame->aStars[iI];
        pStar->fY += pStar->fSpeed * fDt;
        if (pStar->fY > SCREEN_HEIGHT) {
            pStar->fY = -(float)pStar->iSize;
            pStar->fX = (float)(rand() % SCREEN_WIDTH);
        }
    }
}

static void spawn_formation(Game *pGame)
{
    memset(pGame->aAliens, 0, sizeof pGame->aAliens);
    pGame->iAlienCount = 0;
    pGame->fFormationX = SCREEN_WIDTH / 2.0f;
    pGame->iFormationDir = 1;
    pGame->bMelee = false;

    for (int iRow = 0; iRow < 6; iRow++) {
        for (int iCol = 0; iCol < row_count(iRow); iCol++) {
            Alien *pAlien = &pGame->aAliens[pGame->iAlienCount];
            pAlien->iType = row_type(iRow);
            pAlien->iRow = iRow;
            pAlien->iCol = iCol;
            pAlien->fX = slot_x(pGame, iRow, iCol);
            pAlien->fY = slot_y(iRow);
            pAlien->bActive = true;
            pAlien->iEscortLead = -1;
            pGame->iAlienCount++;
        }
    }

    for (int iI = 0; iI < MAX_ALIENS; iI++)
        if (!pGame->aAliens[iI].bActive)
            pGame->aAliens[iI].iEscortLead = -1;
}

static void reset_player(Game *pGame)
{
    pGame->fPlayerX = (SCREEN_WIDTH - PLAYER_W) / 2.0f;
    pGame->bPlayerAlive = true;
    pGame->bPlayerExploding = false;
    pGame->iInvulnUntil = SDL_GetTicks() + INVULN_TIME;
}

static void enter_attract(Game *pGame)
{
    pGame->eMode = MODE_ATTRACT;
    pGame->iLives = 3;
    pGame->iScore = 0;
    pGame->iWave = 1;
    pGame->fFormationSpeed = FORMATION_SPEED;
    memset(pGame->aBullets, 0, sizeof pGame->aBullets);
    memset(pGame->aEnemyBullets, 0, sizeof pGame->aEnemyBullets);
    spawn_formation(pGame);
    reset_player(pGame);
    pGame->iNextDive = SDL_GetTicks() + 1000;
    pGame->iTitleAnim = SDL_GetTicks();
    pGame->bStarting = false;
    pGame->bShowHighScores = false;
    pGame->iAttractTimer = SDL_GetTicks();
}

static void start_game(Game *pGame)
{
    pGame->eMode = MODE_PLAY;
    pGame->iLives = 3;
    pGame->iScore = 0;
    pGame->iWave = 1;
    pGame->iNextExtraLife = 7000;
    pGame->fFormationSpeed = FORMATION_SPEED;
    memset(pGame->aBullets, 0, sizeof pGame->aBullets);
    memset(pGame->aEnemyBullets, 0, sizeof pGame->aEnemyBullets);
    memset(pGame->aExplosions, 0, sizeof pGame->aExplosions);
    spawn_formation(pGame);
    reset_player(pGame);
    pGame->iNextDive = SDL_GetTicks() + 2000;
    play_sequence(SOUND_GAME_START, SOUND_GAME_START_COUNT, 0.18f);
    bIntroPlaying = true;
}

/* ------------------------------------------------------------------------- */
/*  High scores                                                              */
/* ------------------------------------------------------------------------- */

static void highscore_path(char *sPath, size_t iSize)
{
    char *sPref = SDL_GetPrefPath("rud3d0g", "galaxian");
    if (sPref) {
        snprintf(sPath, iSize, "%shighscores.dat", sPref);
        SDL_free(sPref);
    } else {
        snprintf(sPath, iSize, "highscores.dat");
    }
}

static void save_highscores(const Game *pGame)
{
    char sPath[512];
    highscore_path(sPath, sizeof sPath);

    FILE *pFile = fopen(sPath, "w");
    if (!pFile)
        return;

    for (int iI = 0; iI < MAX_HIGHSCORES; iI++)
        fprintf(pFile, "%s %d\n", pGame->aHighScores[iI].sInitials,
                pGame->aHighScores[iI].iScore);
    fclose(pFile);
}

static void load_highscores(Game *pGame)
{
    static const HighScore defaults[] = {
        { "NAM", 20000 }, { "GAL", 15000 }, { "ZAP", 10000 },
        { "ACE", 5000 }, { "SUB", 2500 },
    };

    for (int iI = 0; iI < MAX_HIGHSCORES; iI++) {
        snprintf(pGame->aHighScores[iI].sInitials, 4, "---");
        pGame->aHighScores[iI].iScore = 0;
    }
    for (int iI = 0; iI < (int)(sizeof defaults / sizeof defaults[0]); iI++)
        pGame->aHighScores[iI] = defaults[iI];

    char sPath[512];
    highscore_path(sPath, sizeof sPath);

    FILE *pFile = fopen(sPath, "r");
    if (!pFile)
        return;

    for (int iI = 0; iI < MAX_HIGHSCORES; iI++) {
        char sInit[8];
        int iVal;
        if (fscanf(pFile, "%7s %d", sInit, &iVal) != 2)
            break;
        snprintf(pGame->aHighScores[iI].sInitials, 4, "%.3s", sInit);
        pGame->aHighScores[iI].iScore = iVal;
    }
    fclose(pFile);
}

static bool score_qualifies(const Game *pGame)
{
    return pGame->iScore > 0 &&
           pGame->iScore > pGame->aHighScores[MAX_HIGHSCORES - 1].iScore;
}

static void insert_highscore(Game *pGame, const char *sInitials, int iScore)
{
    int iPos = MAX_HIGHSCORES - 1;
    while (iPos > 0 && pGame->aHighScores[iPos - 1].iScore < iScore)
        iPos--;

    for (int iI = MAX_HIGHSCORES - 1; iI > iPos; iI--)
        pGame->aHighScores[iI] = pGame->aHighScores[iI - 1];

    snprintf(pGame->aHighScores[iPos].sInitials, 4, "%s", sInitials);
    pGame->aHighScores[iPos].iScore = iScore;
    save_highscores(pGame);
}

static void start_initials(Game *pGame)
{
    pGame->eMode = MODE_INITIALS;
    pGame->sInitials[0] = 'A';
    pGame->sInitials[1] = 'A';
    pGame->sInitials[2] = 'A';
    pGame->sInitials[3] = 0;
    pGame->iInitialSlot = 0;
    pGame->iLetter = 0;
    pGame->fRingPos = 0.0f;
}

static void leave_gameover(Game *pGame)
{
    if (score_qualifies(pGame))
        start_initials(pGame);
    else
        enter_attract(pGame);
}

/* ------------------------------------------------------------------------- */
/*  Alien dives                                                              */
/* ------------------------------------------------------------------------- */

static void start_dive(Game *pGame, int iIndex)
{
    Alien *pAlien = &pGame->aAliens[iIndex];

    pAlien->bDiving = true;
    pAlien->bReturning = false;
    pAlien->fDiveT = 0;
    pAlien->fDiveX0 = pAlien->fX;
    pAlien->fDiveY0 = pAlien->fY;
    pAlien->fDiveTargetX = pGame->fPlayerX;
    pAlien->fDiveSwing = (pAlien->fX < pGame->fPlayerX) ? 1.0f : -1.0f;
    pAlien->iNextShot = SDL_GetTicks() + 300;

    switch (pAlien->iType) {
    case ALIEN_BLUE: pAlien->fDiveDuration = 2.2f; break;
    case ALIEN_PURPLE: pAlien->fDiveDuration = 1.9f; break;
    case ALIEN_RED: pAlien->fDiveDuration = 1.7f; break;
    case ALIEN_FLAGSHIP: pAlien->fDiveDuration = 1.9f; break;
    }
    pAlien->fDiveDuration *= VSCALE;
}

static void attach_escorts(Game *pGame, int iFlagshipIndex)
{
    Alien *pFlagship = &pGame->aAliens[iFlagshipIndex];
    pFlagship->iEscortsAtDive = 0;
    pFlagship->iEscortsAlive = 0;

    for (int iSlot = 0; iSlot < 2; iSlot++) {
        int iBest = -1;
        float fBestDist = 1e9f;
        for (int iI = 0; iI < MAX_ALIENS; iI++) {
            Alien *pAlien = &pGame->aAliens[iI];
            if (!pAlien->bActive || pAlien->iType != ALIEN_RED || pAlien->bDiving ||
                pAlien->bReturning || pAlien->iEscortLead >= 0)
                continue;
            float fDist = fabsf(pAlien->fX - pFlagship->fX);
            if (fDist < fBestDist) {
                fBestDist = fDist;
                iBest = iI;
            }
        }
        if (iBest < 0)
            break;

        Alien *pExplosion = &pGame->aAliens[iBest];
        pExplosion->iEscortLead = iFlagshipIndex;
        pExplosion->fEscortSide = (iSlot == 0) ? -1.0f : 1.0f;
        pFlagship->iEscortsAtDive++;
        pFlagship->iEscortsAlive++;
    }
}

static void maybe_shoot(Game *pGame, Alien *pAlien, Uint32 iNow)
{
    if (iNow < pAlien->iNextShot)
        return;

    int iActiveCount = 0;
    for (int iI = 0; iI < MAX_ENEMY_BULLETS; iI++)
        if (pGame->aEnemyBullets[iI].bActive)
            iActiveCount++;
    if (iActiveCount >= 14)
        return;

    spawn_enemy_bullet(pGame, pAlien->fX + ALIEN_W / 2.0f, pAlien->fY + ALIEN_H);
    pAlien->iNextShot = iNow + 450 + rand() % 450;
}

static void finish_dive(Game *pGame, int iIndex)
{
    Alien *pAlien = &pGame->aAliens[iIndex];

    /* Release escorts */
    for (int iI = 0; iI < MAX_ALIENS; iI++) {
        Alien *pExplosion = &pGame->aAliens[iI];
        if (pExplosion->bActive && pExplosion->iEscortLead == iIndex) {
            pExplosion->iEscortLead = -1;
            pExplosion->bDiving = false;
            pExplosion->bReturning = true;
        }
    }

    if (pGame->bMelee && pGame->eMode == MODE_PLAY) {
        /* Melee: attack again immediately from the top */
        pAlien->bDiving = true;
        pAlien->fDiveT = 0;
        pAlien->fY = -ALIEN_H;
        pAlien->fDiveY0 = -ALIEN_H;
        pAlien->fDiveX0 = pAlien->fX;
        pAlien->fDiveTargetX = pGame->fPlayerX;
        pAlien->fDiveSwing = (pAlien->fX < pGame->fPlayerX) ? 1.0f : -1.0f;
        return;
    }

    pAlien->bDiving = false;
    pAlien->bReturning = true;
}

static void kill_alien(Game *pGame, int iIndex, bool bDemo)
{
    Alien *pAlien = &pGame->aAliens[iIndex];
    if (!pAlien->bActive)
        return;

    spawn_explosion(pGame, pAlien->fX + ALIEN_W / 2.0f, pAlien->fY + ALIEN_H / 2.0f, false);

    if (pAlien->iEscortLead >= 0) {
        Alien *lead = &pGame->aAliens[pAlien->iEscortLead];
        if (lead->bActive && lead->iEscortsAlive > 0)
            lead->iEscortsAlive--;
    }

    if (pAlien->iType == ALIEN_FLAGSHIP && pAlien->bDiving) {
        for (int iI = 0; iI < MAX_ALIENS; iI++) {
            Alien *pExplosion = &pGame->aAliens[iI];
            if (pExplosion->bActive && pExplosion->iEscortLead == iIndex) {
                pExplosion->iEscortLead = -1;
                pExplosion->bDiving = true;
                pExplosion->bReturning = false;
                pExplosion->fDiveT = 0.3f;
                pExplosion->fDiveX0 = pExplosion->fX;
                pExplosion->fDiveY0 = pExplosion->fY;
                pExplosion->fDiveDuration = 1.6f;
                pExplosion->fDiveTargetX = pGame->fPlayerX;
                pExplosion->fDiveSwing = (pExplosion->fX < pGame->fPlayerX) ? 1.0f : -1.0f;
                pExplosion->iNextShot = SDL_GetTicks() + 400;
            }
        }
    }

    pAlien->bActive = false;
    pGame->iAlienCount--;

    if (bDemo)
        return;

    int iValue;
    switch (pAlien->iType) {
    case ALIEN_BLUE:
        iValue = pAlien->bDiving ? 60 : 30;
        break;
    case ALIEN_PURPLE:
        iValue = pAlien->bDiving ? 80 : 40;
        break;
    case ALIEN_RED:
        iValue = pAlien->bDiving ? 100 : 50;
        break;
    default:
        if (!pAlien->bDiving) {
            iValue = 60;
        } else if (pAlien->iEscortsAtDive == 2 && pAlien->iEscortsAlive == 0) {
            iValue = 800;
        } else {
            int iN = pAlien->iEscortsAlive;
            if (iN > 2)
                iN = 2;
            iValue = FLAGSHIP_VALUES[iN];
        }
        break;
    }

    pGame->iScore += iValue;
    if (pAlien->iType == ALIEN_FLAGSHIP)
        play_sequence(SOUND_FLAGSHIP_DEATH, SOUND_FLAGSHIP_DEATH_COUNT, 0.25f);
    else
        play_sequence(SOUND_ALIEN_DEATH, SOUND_ALIEN_DEATH_COUNT, 0.22f);
    while (pGame->iScore >= pGame->iNextExtraLife) {
        pGame->iLives++;
        pGame->iNextExtraLife += 7000;
        play_sound(pGame, 0, 660.0f, 1320.0f, 0.3f, 0.4f);
    }
}

static void hit_player(Game *pGame, Uint32 iNow)
{
    if (!pGame->bPlayerAlive || pGame->bPlayerExploding)
        return;

    pGame->bPlayerAlive = false;
    pGame->bPlayerExploding = true;
    pGame->iPlayerExplodeStart = iNow;
    pGame->iLives--;

    play_sound(pGame, 1, 0.0f, 0.0f, 0.5f, 0.7f);
    play_sequence(SOUND_FLAGSHIP_DEATH, SOUND_FLAGSHIP_DEATH_COUNT, 0.25f);

    spawn_explosion(pGame, pGame->fPlayerX + PLAYER_W / 2.0f,
                    PLAYER_Y + PLAYER_H / 2.0f, true);

    for (int iI = 0; iI < MAX_ENEMY_BULLETS; iI++)
        pGame->aEnemyBullets[iI].bActive = false;
}

/* ------------------------------------------------------------------------- */
/*  Per-frame updates                                                        */
/* ------------------------------------------------------------------------- */

static void update_formation(Game *pGame, float fDt)
{
    pGame->fFormationX += pGame->iFormationDir * pGame->fFormationSpeed * fDt;

    if (pGame->fFormationX > FORMATION_MAX_X) {
        pGame->fFormationX = FORMATION_MAX_X;
        pGame->iFormationDir = -1;
    } else if (pGame->fFormationX < FORMATION_MIN_X) {
        pGame->fFormationX = FORMATION_MIN_X;
        pGame->iFormationDir = 1;
    }

    for (int iI = 0; iI < MAX_ALIENS; iI++) {
        Alien *pAlien = &pGame->aAliens[iI];
        if (!pAlien->bActive || pAlien->bDiving || pAlien->bReturning || pAlien->iEscortLead >= 0)
            continue;
        pAlien->fX = slot_x(pGame, pAlien->iRow, pAlien->iCol);
        /* Gentle bob so the swarm feels alive without flipping the sprites */
        pAlien->fY = slot_y(pAlien->iRow) + sinf(SDL_GetTicks() * 0.006f + pAlien->iCol * 0.5f) * 2.0f;
    }
}

static int count_divers(const Game *pGame)
{
    int iN = 0;
    for (int iI = 0; iI < MAX_ALIENS; iI++) {
        const Alien *pAlien = &pGame->aAliens[iI];
        if (pAlien->bActive && (pAlien->bDiving || pAlien->iEscortLead >= 0))
            iN++;
    }
    return iN;
}

/* How many aliens may be attacking at once: one at the start, more as the
 * wave is thinned out and as the player reaches later waves. */
static int allowed_divers(const Game *pGame)
{
    float fCleared = 1.0f - (float)pGame->iAlienCount / 46.0f;
    int allowed = 1 + (pGame->iWave - 1) / 2;

    if (fCleared > 0.4f)
        allowed++;
    if (fCleared > 0.7f)
        allowed++;
    if (fCleared > 0.9f)
        allowed++;
    if (pGame->bMelee)
        allowed += 2;
    if (allowed > 6)
        allowed = 6;
    return allowed;
}

static void schedule_dive(Game *pGame, Uint32 iNow, bool bDemo)
{
    if (pGame->iAlienCount == 0 || iNow < pGame->iNextDive)
        return;

    float fCleared = 1.0f - (float)pGame->iAlienCount / 46.0f;
    if (fCleared < 0.0f)
        fCleared = 0.0f;

    if (!bDemo && count_divers(pGame) >= allowed_divers(pGame)) {
        pGame->iNextDive = iNow + 200;
        return;
    }

    Uint32 iInterval;
    if (bDemo) {
        iInterval = 900 + rand() % 600;
    } else if (pGame->bMelee) {
        iInterval = 300 + rand() % 300;
    } else {
        int iBase = 2200 - pGame->iWave * 120 - (int)(fCleared * 900);
        if (iBase < 600)
            iBase = 600;
        iInterval = iBase + rand() % 600;
    }
    pGame->iNextDive = iNow + iInterval;

    int aiCandidates[MAX_ALIENS];
    int iN = 0;
    for (int iI = 0; iI < MAX_ALIENS; iI++) {
        Alien *pAlien = &pGame->aAliens[iI];
        if (pAlien->bActive && !pAlien->bDiving && !pAlien->bReturning && pAlien->iEscortLead < 0)
            aiCandidates[iN++] = iI;
    }
    if (iN == 0)
        return;

    int iPick = aiCandidates[rand() % iN];

    /* Flagships bring their escort convoy once the wave is warmed up */
    if (!bDemo && pGame->aAliens[iPick].iType == ALIEN_FLAGSHIP &&
        (fCleared > 0.25f || pGame->iWave > 1)) {
        attach_escorts(pGame, iPick);
        start_dive(pGame, iPick);
        return;
    }

    start_dive(pGame, iPick);
}

static void update_dives(Game *pGame, float fDt, Uint32 iNow, bool bDemo)
{
    schedule_dive(pGame, iNow, bDemo);

    for (int iI = 0; iI < MAX_ALIENS; iI++) {
        Alien *pAlien = &pGame->aAliens[iI];
        if (!pAlien->bActive)
            continue;

        /* Escorts ride along with their flagship */
        if (pAlien->iEscortLead >= 0) {
            Alien *lead = &pGame->aAliens[pAlien->iEscortLead];
            if (lead->bActive && lead->bDiving) {
                pAlien->fX = lead->fX + pAlien->fEscortSide * 60.0f;
                pAlien->fY = lead->fY + 40.0f;
                maybe_shoot(pGame, pAlien, iNow);
                continue;
            }
            pAlien->iEscortLead = -1;
        }

        if (pAlien->bReturning) {
            float fTx = slot_x(pGame, pAlien->iRow, pAlien->iCol);
            float fTy = slot_y(pAlien->iRow);
            pAlien->fX += (fTx - pAlien->fX) * fDt * 6.0f;
            pAlien->fY += 160.0f * fDt;
            if (pAlien->fY >= fTy) {
                pAlien->fY = fTy;
                pAlien->fX = fTx;
                pAlien->bReturning = false;
            }
            continue;
        }

        if (!pAlien->bDiving)
            continue;

        pAlien->fDiveT += fDt / pAlien->fDiveDuration;
        float fT = pAlien->fDiveT;

        if (fT >= 1.0f) {
            finish_dive(pGame, iI);
            continue;
        }

        pAlien->fY = pAlien->fDiveY0 + (SCREEN_HEIGHT + 50.0f - pAlien->fDiveY0) * fT;

        float fAmp, fFreq;
        switch (pAlien->iType) {
        case ALIEN_BLUE: fAmp = 55.0f; fFreq = 1.6f; break;
        case ALIEN_PURPLE: fAmp = 115.0f; fFreq = 1.1f; break;
        case ALIEN_RED: fAmp = 75.0f; fFreq = 1.3f; break;
        default: fAmp = 70.0f; fFreq = 1.3f; break;
        }

        float fBase = pAlien->fDiveX0 + (pAlien->fDiveTargetX - pAlien->fDiveX0) * fT;
        pAlien->fX = fBase + sinf(fT * PI * fFreq) * fAmp * pAlien->fDiveSwing;

        if (pGame->bMelee && !bDemo)
            pAlien->fX += (pGame->fPlayerX - pAlien->fX) * fDt * 1.2f;

        if (pAlien->fX < 0)
            pAlien->fX = 0;
        if (pAlien->fX > SCREEN_WIDTH - ALIEN_W)
            pAlien->fX = SCREEN_WIDTH - ALIEN_W;

        maybe_shoot(pGame, pAlien, iNow);
    }
}

static void update_bullets(Game *pGame, float fDt, Uint32 iNow, bool bDemo)
{
    /* Player shots */
    for (int iI = 0; iI < MAX_BULLETS; iI++) {
        Bullet *pBullet = &pGame->aBullets[iI];
        if (!pBullet->bActive)
            continue;

        pBullet->fX += pBullet->fVx * fDt;
        pBullet->fY += pBullet->fVy * fDt;
        if (pBullet->fY + BULLET_H < 0) {
            pBullet->bActive = false;
            continue;
        }

        for (int iJ = 0; iJ < MAX_ALIENS; iJ++) {
            Alien *pAlien = &pGame->aAliens[iJ];
            if (!pAlien->bActive)
                continue;
            if (rects_overlap(pBullet->fX, pBullet->fY, BULLET_W, BULLET_H,
                              pAlien->fX, pAlien->fY, ALIEN_W, ALIEN_H)) {
                pBullet->bActive = false;
                kill_alien(pGame, iJ, bDemo);
                break;
            }
        }
    }

    /* Enemy shots */
    for (int iI = 0; iI < MAX_ENEMY_BULLETS; iI++) {
        Bullet *pBullet = &pGame->aEnemyBullets[iI];
        if (!pBullet->bActive)
            continue;

        pBullet->fX += pBullet->fVx * fDt;
        pBullet->fY += pBullet->fVy * fDt;

        if (pBullet->fY > SCREEN_HEIGHT + BULLET_H || pBullet->fX < -BULLET_W ||
            pBullet->fX > SCREEN_WIDTH) {
            pBullet->bActive = false;
            continue;
        }

        if (!bDemo && pGame->bPlayerAlive && iNow >= pGame->iInvulnUntil &&
            rects_overlap(pBullet->fX, pBullet->fY, BULLET_W, BULLET_H,
                          pGame->fPlayerX, PLAYER_Y, PLAYER_W, PLAYER_H)) {
            pBullet->bActive = false;
            hit_player(pGame, iNow);
        }
    }
}

static void update_player(Game *pGame, float fDt)
{
    if (!pGame->bPlayerAlive || pGame->bPlayerExploding)
        return;

    const Uint8 *pKeys = SDL_GetKeyboardState(NULL);
    if (pKeys[SDL_SCANCODE_LEFT] || pKeys[SDL_SCANCODE_A])
        pGame->fPlayerX -= PLAYER_SPEED * fDt;
    if (pKeys[SDL_SCANCODE_RIGHT] || pKeys[SDL_SCANCODE_D])
        pGame->fPlayerX += PLAYER_SPEED * fDt;

    if (pGame->fPlayerX < 0)
        pGame->fPlayerX = 0;
    if (pGame->fPlayerX > SCREEN_WIDTH - PLAYER_W)
        pGame->fPlayerX = SCREEN_WIDTH - PLAYER_W;
}

static void update_demo_player(Game *pGame, float fDt, Uint32 iNow)
{
    static Uint32 iDemoNextShot = 0;

    /* Chase the lowest diving alien */
    float fTargetX = SCREEN_WIDTH / 2.0f;
    Alien *iBest = NULL;
    for (int iI = 0; iI < MAX_ALIENS; iI++) {
        Alien *pAlien = &pGame->aAliens[iI];
        if (pAlien->bActive && pAlien->bDiving && (!iBest || pAlien->fY > iBest->fY))
            iBest = pAlien;
    }
    if (iBest)
        fTargetX = iBest->fX + ALIEN_W / 2.0f - PLAYER_W / 2.0f;

    float fDiff = fTargetX - pGame->fPlayerX;
    float fStep = PLAYER_SPEED * 0.8f * fDt;
    if (fabsf(fDiff) < fStep)
        pGame->fPlayerX = fTargetX;
    else
        pGame->fPlayerX += fDiff > 0 ? fStep : -fStep;

    if (pGame->fPlayerX < 0)
        pGame->fPlayerX = 0;
    if (pGame->fPlayerX > SCREEN_WIDTH - PLAYER_W)
        pGame->fPlayerX = SCREEN_WIDTH - PLAYER_W;

    if (iBest && !any_player_bullet_active(pGame) && iNow >= iDemoNextShot) {
        spawn_player_bullet(pGame);
        iDemoNextShot = iNow + 500;
    }
}

static void check_player_hits(Game *pGame, Uint32 iNow)
{
    if (!pGame->bPlayerAlive || iNow < pGame->iInvulnUntil)
        return;

    for (int iI = 0; iI < MAX_ALIENS; iI++) {
        Alien *pAlien = &pGame->aAliens[iI];
        if (!pAlien->bActive)
            continue;
        if (rects_overlap(pAlien->fX, pAlien->fY, ALIEN_W, ALIEN_H,
                          pGame->fPlayerX, PLAYER_Y, PLAYER_W, PLAYER_H)) {
            kill_alien(pGame, iI, false);
            hit_player(pGame, iNow);
            break;
        }
    }
}

static void check_wave(Game *pGame)
{
    if (pGame->iAlienCount == 0) {
        if (pGame->eMode == MODE_PLAY) {
            pGame->iWave++;
            if (pGame->fFormationSpeed < 70.0f)
                pGame->fFormationSpeed += 6.0f;
        }
        spawn_formation(pGame);
        memset(pGame->aEnemyBullets, 0, sizeof pGame->aEnemyBullets);
        return;
    }

    if (pGame->eMode == MODE_PLAY && pGame->iAlienCount <= 6)
        pGame->bMelee = true;
}

/* ------------------------------------------------------------------------- */
/*  Public API                                                               */
/* ------------------------------------------------------------------------- */

bool initGame(Game *pGame)
{
    memset(pGame, 0, sizeof *pGame);
    srand((unsigned)time(NULL));
    init_starfield(pGame);

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }

    /* Largest exact 3:4 window: 90% of the display height (target 3x cap) */
    int iWinH = SCREEN_HEIGHT * DEFAULT_SCALE;
    int iDeskW = 0, iDeskH = 0;

    SDL_DisplayMode displayMode;
    if (SDL_GetDesktopDisplayMode(0, &displayMode) == 0 && displayMode.w > 0 && displayMode.h > 0) {
        iDeskW = displayMode.w;
        iDeskH = displayMode.h;
    } else {
        SDL_Rect usable;
        if (SDL_GetDisplayUsableBounds(0, &usable) == 0) {
            iDeskW = usable.w;
            iDeskH = usable.h;
        }
    }
    if (iDeskW > 0 && iDeskH > 0) {
        int iMaxH = iDeskH * 90 / 100;
        int iMaxW = iDeskW - 20;
        int iHByW = iMaxW * 4 / 3;           /* height limited by width */
        if (iHByW < iMaxH)
            iMaxH = iHByW;
        iWinH = iMaxH;
    }
    int iWinW = iWinH * 3 / 4;

    pGame->pWindow = SDL_CreateWindow("Galaxian",
                                   SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                   iWinW, iWinH,
                                   SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    if (!pGame->pWindow) {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return false;
    }

    /* If the window manager clamped the window, restore the 3:4 shape */
    int iAw = 0, iAh = 0;

    SDL_GetWindowSize(pGame->pWindow, &iAw, &iAh);
    SDL_SetWindowSize(pGame->pWindow, iWinW, iWinH);
    SDL_GetWindowSize(pGame->pWindow, &iAw, &iAh);

    if (iAw > 0 && iAh > 0 && iAw * 4 != iAh * 3) {
        int iFitH = iAh;
        int iFitW = iFitH * 3 / 4;
        if (iFitW > iAw) {
            iFitW = iAw;
            iFitH = iFitW * 4 / 3;
        }
        SDL_SetWindowSize(pGame->pWindow, iFitW, iFitH);
        SDL_GetWindowSize(pGame->pWindow, &iAw, &iAh);
    }
    fprintf(stderr, "Galaxian window: %dx%d (desktop %dx%d)\n",
            iAw, iAh, iDeskW, iDeskH);

    pGame->pRenderer = SDL_CreateRenderer(pGame->pWindow, -1, SDL_RENDERER_ACCELERATED);
    if (!pGame->pRenderer)
        pGame->pRenderer = SDL_CreateRenderer(pGame->pWindow, -1, SDL_RENDERER_SOFTWARE);
    if (!pGame->pRenderer) {
        fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(pGame->pWindow);
        SDL_Quit();
        return false;
    }

    SDL_SetRenderDrawBlendMode(pGame->pRenderer, SDL_BLENDMODE_BLEND);

    pGame->pTarget = SDL_CreateTexture(pGame->pRenderer, SDL_PIXELFORMAT_ARGB8888,
                                     SDL_TEXTUREACCESS_TARGET,
                                     SCREEN_WIDTH, SCREEN_HEIGHT);
    if (!pGame->pTarget) {
        fprintf(stderr, "SDL_CreateTexture failed: %s\n", SDL_GetError());
        SDL_DestroyRenderer(pGame->pRenderer);
        SDL_DestroyWindow(pGame->pWindow);
        SDL_Quit();
        return false;
    }
    SDL_SetTextureBlendMode(pGame->pTarget, SDL_BLENDMODE_NONE);

    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = SAMPLE_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 1;
    want.samples = 512;
    want.callback = audio_callback;
    want.userdata = pGame;
    pGame->iAudio = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (pGame->iAudio)
        SDL_PauseAudioDevice(pGame->iAudio, 0);

    pGame->bRunning = true;
    load_highscores(pGame);
    enter_attract(pGame);
    return true;
}

void handleEvents(Game *pGame)
{
    SDL_Event event;

    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_QUIT) {
            pGame->bRunning = false;
        } else if (event.type == SDL_WINDOWEVENT &&
                   event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED &&
                   !pGame->bFullscreen) {
            /* Keep the 3:4 aspect when the window is resized */
            int iWw = event.window.data1;
            int iWh = event.window.data2;
            if (iWw > 0 && iWh > 0 && abs(iWw * 4 - iWh * 3) > 4) {
                int iH = iWh;
                int iW = iH * 3 / 4;
                if (iW > iWw) {
                    iW = iWw;
                    iH = iW * 4 / 3;
                }
                SDL_SetWindowSize(pGame->pWindow, iW, iH);
            }
        } else if (event.type == SDL_KEYDOWN && event.key.repeat == 0) {
            SDL_Scancode eSc = event.key.keysym.scancode;

            if (eSc == SDL_SCANCODE_F11) {
                pGame->bFullscreen = !pGame->bFullscreen;
                SDL_SetWindowFullscreen(pGame->pWindow,
                    pGame->bFullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
            } else if (eSc == SDL_SCANCODE_ESCAPE) {
                pGame->bRunning = false;
            } else if (pGame->eMode == MODE_ATTRACT) {
                if ((eSc == SDL_SCANCODE_SPACE || eSc == SDL_SCANCODE_RETURN) &&
                    !pGame->bStarting) {
                    pGame->bStarting = true;
                    pGame->iModeTimer = SDL_GetTicks();
                }
            } else if (pGame->eMode == MODE_PLAY) {
                if (eSc == SDL_SCANCODE_SPACE && pGame->bPlayerAlive &&
                    !pGame->bPlayerExploding &&
                    !any_player_bullet_active(pGame)) {
                    spawn_player_bullet(pGame);
                    play_sound(pGame, 1, 0.0f, 0.0f, 0.13f, 0.5f);
                }
            } else if (pGame->eMode == MODE_GAMEOVER) {
                if (eSc == SDL_SCANCODE_SPACE || eSc == SDL_SCANCODE_RETURN)
                    leave_gameover(pGame);
            } else if (pGame->eMode == MODE_INITIALS) {
                if (eSc == SDL_SCANCODE_LEFT) {
                    pGame->iLetter = (pGame->iLetter + 25) % 26;
                } else if (eSc == SDL_SCANCODE_RIGHT) {
                    pGame->iLetter = (pGame->iLetter + 1) % 26;
                } else if (eSc == SDL_SCANCODE_SPACE || eSc == SDL_SCANCODE_RETURN) {
                    pGame->sInitials[pGame->iInitialSlot] =
                        (char)('A' + pGame->iLetter);
                    pGame->iInitialSlot++;
                    if (pGame->iInitialSlot >= 3) {
                        insert_highscore(pGame, pGame->sInitials, pGame->iScore);
                        enter_attract(pGame);
                    }
                } else if (eSc == SDL_SCANCODE_BACKSPACE &&
                           pGame->iInitialSlot > 0) {
                    pGame->iInitialSlot--;
                }
            }
        }
    }
}

void updateGame(Game *pGame)
{
    static Uint32 iLast = 0;
    Uint32 iNow = SDL_GetTicks();
    float fDt = iLast ? (iNow - iLast) / 1000.0f : 1.0f / 60.0f;
    if (fDt > 0.05f)
        fDt = 0.05f;
    iLast = iNow;

    update_starfield(pGame, fDt);

    /* Smoothly rotate the initials ring toward the selected letter */
    if (pGame->eMode == MODE_INITIALS) {
        float fDelta = (float)pGame->iLetter - pGame->fRingPos;
        while (fDelta > 13.0f)
            fDelta -= 26.0f;
        while (fDelta < -13.0f)
            fDelta += 26.0f;
        float fStep = fDt * 10.0f;
        if (fStep > 1.0f)
            fStep = 1.0f;
        pGame->fRingPos += fDelta * fStep;
    }

    if (pGame->eMode == MODE_GAMEOVER && iNow - pGame->iModeTimer > GAMEOVER_TIME)
        leave_gameover(pGame);

    /* Attract mode alternates between the demo and the high score table */
    if (pGame->eMode == MODE_ATTRACT) {
        Uint32 iPeriod = pGame->bShowHighScores ? ATTRACT_TABLE_TIME : ATTRACT_DEMO_TIME;
        if (iNow - pGame->iAttractTimer > iPeriod) {
            pGame->bShowHighScores = !pGame->bShowHighScores;
            pGame->iAttractTimer = iNow;
        }
    }

    /* Let the title spin out before the game begins */
    if (pGame->eMode == MODE_ATTRACT && pGame->bStarting &&
        iNow - pGame->iModeTimer >= TITLE_OUT_TIME)
        start_game(pGame);

    bool bDemo = pGame->eMode != MODE_PLAY;

    /* Background swarm hum only while actually playing, after the intro tune */
    pGame->bSwarmOn = pGame->eMode == MODE_PLAY && pGame->iAlienCount > 0 &&
                     !bIntroPlaying;
    int iTones = pGame->iAlienCount;
    if (iTones > 3)
        iTones = 3;
    pGame->iSwarmTones = iTones;

    /* Tempo rises as the swarm is thinned out */
    float fCleared = 1.0f - (float)pGame->iAlienCount / 46.0f;
    if (fCleared < 0.0f)
        fCleared = 0.0f;
    pGame->fSwarmRate = 0.45f + fCleared * 2.5f;

    update_formation(pGame, fDt);
    update_dives(pGame, fDt, iNow, bDemo);
    update_siren(pGame);
    update_bullets(pGame, fDt, iNow, bDemo);
    update_explosions(pGame, iNow);
    update_melody(pGame, iNow);

    if (bDemo)
        update_demo_player(pGame, fDt, iNow);
    else
        update_player(pGame, fDt);

    if (pGame->eMode == MODE_PLAY)
        check_player_hits(pGame, iNow);

    if (pGame->eMode == MODE_PLAY && pGame->bPlayerExploding &&
        iNow - pGame->iPlayerExplodeStart > PLAYER_EXPLOSION_TIME) {
        pGame->bPlayerExploding = false;
        if (pGame->iLives > 0) {
            reset_player(pGame);
        } else {
            pGame->eMode = MODE_GAMEOVER;
            pGame->iModeTimer = iNow;
            pGame->bPlayerAlive = false;
        }
    }

    check_wave(pGame);
}

/* ------------------------------------------------------------------------- */
/*  Rendering                                                                */
/* ------------------------------------------------------------------------- */

static void draw_bitmap(SDL_Renderer *pRenderer, const char *const *aRows, int iW, int iH,
                        float fX, float fY, int iPx,
                        SDL_Color body, SDL_Color hi, SDL_Color accent)
{
    for (int iJ = 0; iJ < iH; iJ++) {
        for (int iI = 0; iI < iW && aRows[iJ][iI]; iI++) {
            char cCh = aRows[iJ][iI];
            SDL_Color colorPixel;
            if (cCh == '#')
                colorPixel = body;
            else if (cCh == '+')
                colorPixel = hi;
            else if (cCh == '.')
                colorPixel = accent;
            else
                continue;
            SDL_SetRenderDrawColor(pRenderer, colorPixel.r, colorPixel.g, colorPixel.b, 255);
            SDL_Rect rectP = { (int)fX + iI * iPx, (int)fY + iJ * iPx, iPx, iPx };
            SDL_RenderFillRect(pRenderer, &rectP);
        }
    }
}

static void draw_alien(SDL_Renderer *pRenderer, const Alien *pAlien, Uint32 iNow)
{
    SDL_Color body, hi, accent;

    switch (pAlien->iType) {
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

    const char *const *aSprite;
    int iW = 13, iH = 8;
    float fY = pAlien->fY;

    if (pAlien->iType == ALIEN_FLAGSHIP) {
        aSprite = SPRITE_FLAGSHIP_A;
        iW = 11;
        iH = 11;
        fY = pAlien->fY - 6.0f; /* centre the taller art on the hitbox */
    } else {
        /* Wing-flap animation cycles through the three ROM frames */
        static const char *const *const aFrames[] = {
            SPRITE_ESCORT_A, SPRITE_ESCORT_B, SPRITE_ESCORT_C, SPRITE_ESCORT_B,
        };
        aSprite = aFrames[(iNow / 180) % 4];
    }

    draw_bitmap(pRenderer, aSprite, iW, iH, pAlien->fX - (pAlien->iType == ALIEN_FLAGSHIP ? 0.0f : 4.0f), fY, 4, body, hi, accent);
}

static void draw_explosion(SDL_Renderer *pRenderer, const Explosion *pExplosion, Uint32 iNow)
{
    Uint32 iDur = pExplosion->bBig ? PLAYER_EXPLOSION_TIME : EXPLOSION_TIME;
    Uint32 iElapsed = iNow - pExplosion->iStart;
    if (iElapsed >= iDur)
        return;

    float fT = (float)iElapsed / iDur;
    float fRadius = (pExplosion->bBig ? 12.0f : 5.0f) + (pExplosion->bBig ? 70.0f : 28.0f) * fT;
    int iFragments = pExplosion->bBig ? 14 : 8;
    int iSize = (int)((1.0f - fT) * (pExplosion->bBig ? 10.0f : 5.0f)) + 1;

    for (int iI = 0; iI < iFragments; iI++) {
        float fAng = iI * (2 * PI / iFragments) + fT * 3.0f;
        float fx = pExplosion->fX + cosf(fAng) * fRadius;
        float fy = pExplosion->fY + sinf(fAng) * fRadius * 0.7f;
        int iGreen = (int)(255 * (1.0f - fT));
        SDL_SetRenderDrawColor(pRenderer, 255, iGreen, iGreen / 2, 255);
        SDL_Rect rectP = { (int)fx, (int)fy, iSize, iSize };
        SDL_RenderFillRect(pRenderer, &rectP);
    }
}

static void draw_player_ship(SDL_Renderer *pRenderer, float fX, float fY, SDL_Color color, int iScale)
{
    SDL_Color hi = { 200, 200, 220, 255 };   /* white wings */
    SDL_Color accent = { 224, 0, 0, 255 };   /* red nose */
    draw_bitmap(pRenderer, SPRITE_PLAYER, 13, 16, fX, fY, iScale, color, hi, accent);
}

/* ------------------------------------------------------------------------- */
/*  5x7 bitmap font for on-screen text                                        */
/* ------------------------------------------------------------------------- */

typedef struct {
    char cCh;
    unsigned char aRows[7];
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

static const unsigned char *glyph_rows(char cCh)
{
    for (size_t iI = 0; iI < sizeof FONT / sizeof FONT[0]; iI++)
        if (FONT[iI].cCh == cCh)
            return FONT[iI].aRows;
    return NULL;
}

static int text_width(const char *sText, int iScale)
{
    int iN = (int)strlen(sText);
    return iN > 0 ? (iN * 6 - 1) * iScale : 0;
}

static void draw_text(SDL_Renderer *pRenderer, const char *sText, int iX, int iY,
                      int iScale, SDL_Color color)
{
    SDL_SetRenderDrawColor(pRenderer, color.r, color.g, color.b, 255);

    for (; *sText; sText++) {
        const unsigned char *aRows = glyph_rows(*sText);
        if (aRows) {
            for (int iJ = 0; iJ < 7; iJ++) {
                for (int iI = 0; iI < 5; iI++) {
                    if (aRows[iJ] & (1 << (4 - iI))) {
                        SDL_Rect rectP = { iX + iI * iScale, iY + iJ * iScale, iScale, iScale };
                        SDL_RenderFillRect(pRenderer, &rectP);
                    }
                }
            }
        }
        iX += 6 * iScale;
    }
}

static void draw_text_centered(SDL_Renderer *pRenderer, const char *sText, int iY,
                               int iScale, SDL_Color color)
{
    draw_text(pRenderer, sText, (SCREEN_WIDTH - text_width(sText, iScale)) / 2, iY,
              iScale, color);
}

/* Draws text whose pixels spiral in from a ring around the centre.
 * t = 1 means fully assembled. */
static void draw_text_spiral(SDL_Renderer *pRenderer, const char *sText, int iY, int iScale,
                             SDL_Color color, float fT)
{
    int iX0 = (SCREEN_WIDTH - text_width(sText, iScale)) / 2;
    int iIndex = 0;

    SDL_SetRenderDrawColor(pRenderer, color.r, color.g, color.b, 255);

    for (const char *sP = sText; *sP; sP++, iX0 += 6 * iScale) {
        const unsigned char *aRows = glyph_rows(*sP);
        if (!aRows)
            continue;
        for (int iJ = 0; iJ < 7; iJ++) {
            for (int iI = 0; iI < 5; iI++) {
                if (!(aRows[iJ] & (1 << (4 - iI))))
                    continue;
                float fAngle = iIndex * 2.39996f; /* golden angle spreads them out */
                float fRadius = (200.0f + (iIndex % 10) * 26.0f) * (1.0f - fT);
                float fPx = iX0 + iI * iScale + fRadius * cosf(fAngle + fT * 5.0f);
                float fPy = iY + iJ * iScale + fRadius * sinf(fAngle + fT * 5.0f);
                SDL_Rect rectQ = { (int)fPx, (int)fPy, iScale, iScale };
                SDL_RenderFillRect(pRenderer, &rectQ);
                iIndex++;
            }
        }
    }
}

/* Stable title with each character drifting on its own little orbit,
 * like the aliens bobbing in the swarm. */
static void draw_title_wobble(SDL_Renderer *pRenderer, const char *sText, int iY,
                             int iScale, SDL_Color color, Uint32 iNow)
{
    int iX = (SCREEN_WIDTH - text_width(sText, iScale)) / 2;

    for (int iI = 0; sText[iI]; iI++) {
        char sCh[2] = { sText[iI], 0 };
        float fDy = sinf(iNow * 0.006f + iI * 0.8f) * 4.0f;
        float fDx = sinf(iNow * 0.004f + iI * 1.3f) * 2.0f;
        draw_text(pRenderer, sCh, iX + (int)fDx, iY + (int)fDy, iScale, color);
        iX += 6 * iScale;
    }
}

static void draw_text_scaled(SDL_Renderer *pRenderer, const char *sText,
                             float fX, float fY, float fScale, SDL_Color color)
{
    SDL_SetRenderDrawColor(pRenderer, color.r, color.g, color.b, 255);

    int iPx = (int)(fScale + 0.5f);
    if (iPx < 1)
        iPx = 1;

    for (const char *sP = sText; *sP; sP++, fX += 6.0f * fScale) {
        const unsigned char *aRows = glyph_rows(*sP);
        if (!aRows)
            continue;
        for (int iJ = 0; iJ < 7; iJ++) {
            for (int iI = 0; iI < 5; iI++) {
                if (aRows[iJ] & (1 << (4 - iI))) {
                    SDL_Rect rectP = { (int)(fX + iI * fScale),
                                       (int)(fY + iJ * fScale), iPx, iPx };
                    SDL_RenderFillRect(pRenderer, &rectP);
                }
            }
        }
    }
}

static void draw_highscore_table(SDL_Renderer *pRenderer, const Game *pGame)
{
    SDL_Color yellow = { 255, 225, 80, 255 };
    SDL_Color white = { 235, 235, 235, 255 };
    SDL_Color dim = { 130, 130, 130, 255 };

    draw_text_centered(pRenderer, "HIGH SCORES", 140, 4, yellow);

    char sBuf[32];
    for (int iI = 0; iI < MAX_HIGHSCORES; iI++) {
        const HighScore *pEntry = &pGame->aHighScores[iI];
        if (pEntry->iScore > 0)
            snprintf(sBuf, sizeof sBuf, "%d %d %s", iI + 1, pEntry->iScore,
                     pEntry->sInitials);
        else
            snprintf(sBuf, sizeof sBuf, "%d ---- ---", iI + 1);
        draw_text_centered(pRenderer, sBuf, 250 + iI * 58, 2,
                           pEntry->iScore > 0 ? white : dim);
    }
}

static void draw_initials_screen(SDL_Renderer *pRenderer, const Game *pGame, Uint32 iNow)
{
    SDL_Color yellow = { 255, 225, 80, 255 };
    SDL_Color white = { 235, 235, 235, 255 };

    draw_text_centered(pRenderer, "NEW HIGH SCORE", 100, 3, yellow);

    char sBuf[32];
    snprintf(sBuf, sizeof sBuf, "SCORE %d", pGame->iScore);
    draw_text_centered(pRenderer, sBuf, 170, 3, white);

    /* Letter ring: the letter at the top is the selected one. The ring
     * position is animated, and each letter zooms with its closeness using
     * a steep logarithmic falloff. */
    float fCx = SCREEN_WIDTH / 2.0f;
    float fCy = 520.0f;
    float fRadius = 230.0f;
    for (int iL = 0; iL < 26; iL++) {
        float fOffset = (iL - pGame->fRingPos) * (2.0f * PI / 26.0f);
        float fAngle = -PI / 2.0f + fOffset;
        float fCloseness = cosf(fOffset);
        if (fCloseness < 0.0f)
            fCloseness = 0.0f;

        /* 1 at the top, falling off logarithmically towards the sides */
        float fFall = 1.0f - logf(1.0f + (1.0f - fCloseness) * 9.0f) / logf(10.0f);
        float fScale = 2.0f + 4.0f * fFall;

        char sCh[2] = { (char)('A' + iL), 0 };
        float fPx = fCx + cosf(fAngle) * fRadius - 5.0f * fScale / 2.0f;
        float fPy = fCy + sinf(fAngle) * fRadius - 7.0f * fScale / 2.0f;

        SDL_Color letterColor = {
            255,
            (Uint8)(235.0f - 175.0f * fFall),
            (Uint8)(235.0f - 175.0f * fFall),
            255
        };
        draw_text_scaled(pRenderer, sCh, fPx, fPy, fScale, letterColor);
    }

    /* Selection box around the letter at the top */
    float fBoxW = 5.0f * 6.0f + 18.0f;
    float fBoxH = 7.0f * 6.0f + 18.0f;
    SDL_Rect selBox = { (int)(fCx - fBoxW / 2.0f),
                        (int)(fCy - fRadius - fBoxH / 2.0f),
                        (int)fBoxW, (int)fBoxH };
    SDL_SetRenderDrawColor(pRenderer, yellow.r, yellow.g, yellow.b, 255);
    SDL_RenderDrawRect(pRenderer, &selBox);

    SDL_Rect selBoxInner = { selBox.x + 3, selBox.y + 3,
                             selBox.w - 6, selBox.h - 6 };
    SDL_RenderDrawRect(pRenderer, &selBoxInner);

    /* The three initials being entered */
    for (int iS = 0; iS < 3; iS++) {
        char cShow;
        bool bCurrent = iS == pGame->iInitialSlot;
        if (iS < pGame->iInitialSlot)
            cShow = pGame->sInitials[iS];
        else if (bCurrent && ((iNow / 250) % 2) == 0)
            cShow = (char)('A' + pGame->iLetter);
        else
            cShow = '-';
        char sCh[2] = { cShow, 0 };
        draw_text(pRenderer, sCh, SCREEN_WIDTH / 2 - 90 + iS * 70, 840, 5,
                  bCurrent ? yellow : white);
    }

    draw_text_centered(pRenderer, "ARROWS TO SPIN  SPACE TO SELECT", 950, 2, white);
}

void renderGame(Game *pGame)
{
    SDL_Renderer *pRenderer = pGame->pRenderer;
    Uint32 iNow = SDL_GetTicks();

    /* Draw the whole game at its native low resolution */
    SDL_SetRenderTarget(pRenderer, pGame->pTarget);
    SDL_SetRenderDrawColor(pRenderer, 0, 0, 0, 255);
    SDL_RenderClear(pRenderer);

    /* Scrolling starfield */
    for (int iI = 0; iI < MAX_STARS; iI++) {
        const Star *pStar = &pGame->aStars[iI];
        SDL_SetRenderDrawColor(pRenderer, pStar->color.r, pStar->color.g,
                               pStar->color.b, 255);
        SDL_Rect starRect = { (int)pStar->fX, (int)pStar->fY, pStar->iSize, pStar->iSize };
        SDL_RenderFillRect(pRenderer, &starRect);
    }

    /* Aliens */
    for (int iI = 0; iI < MAX_ALIENS; iI++)
        if (pGame->aAliens[iI].bActive)
            draw_alien(pRenderer, &pGame->aAliens[iI], iNow);

    /* Player ship (blinks while invulnerable in play) */
    bool blink = pGame->eMode == MODE_PLAY && iNow < pGame->iInvulnUntil &&
                 ((iNow / 100) % 2) == 1;
    if (pGame->bPlayerAlive && !blink) {
        SDL_Color ship = { 0, 195, 217, 255 };
        draw_player_ship(pRenderer, pGame->fPlayerX, PLAYER_Y, ship, 4);
    }

    /* Bullets */
    SDL_SetRenderDrawColor(pRenderer, 255, 255, 255, 255);
    for (int iI = 0; iI < MAX_BULLETS; iI++) {
        Bullet *pBullet = &pGame->aBullets[iI];
        if (pBullet->bActive) {
            SDL_Rect rectP = { (int)pBullet->fX, (int)pBullet->fY, BULLET_W, BULLET_H };
            SDL_RenderFillRect(pRenderer, &rectP);
        }
    }
    SDL_SetRenderDrawColor(pRenderer, 255, 60, 60, 255);
    for (int iI = 0; iI < MAX_ENEMY_BULLETS; iI++) {
        Bullet *pBullet = &pGame->aEnemyBullets[iI];
        if (pBullet->bActive) {
            SDL_Rect rectP = { (int)pBullet->fX, (int)pBullet->fY, BULLET_W, BULLET_H };
            SDL_RenderFillRect(pRenderer, &rectP);
        }
    }

    /* Explosions */
    for (int iI = 0; iI < MAX_EXPLOSIONS; iI++)
        if (pGame->aExplosions[iI].bActive)
            draw_explosion(pRenderer, &pGame->aExplosions[iI], iNow);

    /* On-screen text */
    char sBuf[64];
    bool bBlinkOn = ((iNow / 500) % 2) == 0;
    SDL_Color white = { 235, 235, 235, 255 };

    if (pGame->eMode == MODE_ATTRACT && pGame->bShowHighScores) {
        SDL_SetRenderDrawColor(pRenderer, 0, 0, 0, 255);
        SDL_Rect dim = { 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT };
        SDL_RenderFillRect(pRenderer, &dim);

        draw_highscore_table(pRenderer, pGame);
        if (bBlinkOn)
            draw_text_centered(pRenderer, "PRESS SPACE TO START", 950, 2, white);
    } else if (pGame->eMode == MODE_ATTRACT) {
        SDL_Color yellow = { 255, 225, 80, 255 };

        /* Title spirals in; when starting, it spirals back out */
        float fT;
        if (pGame->bStarting) {
            fT = 1.0f - (float)(iNow - pGame->iModeTimer) / TITLE_OUT_TIME;
        } else {
            fT = (float)(iNow - pGame->iTitleAnim) / GAMEOVER_ANIM_TIME;
        }
        if (fT < 0.0f)
            fT = 0.0f;
        if (fT > 1.0f)
            fT = 1.0f;
        float fEase = fT * fT * (3.0f - 2.0f * fT);

        if (fT < 1.0f)
            draw_text_spiral(pRenderer, "GALAXIAN", 420, 8, yellow, fEase);
        else
            draw_title_wobble(pRenderer, "GALAXIAN", 420, 8, yellow, iNow);
        if (fT >= 1.0f && bBlinkOn)
            draw_text_centered(pRenderer, "PRESS SPACE TO START", 560, 2, white);
    } else if (pGame->eMode == MODE_PLAY) {
        snprintf(sBuf, sizeof sBuf, "SCORE %d", pGame->iScore);
        draw_text(pRenderer, sBuf, 8, 8, 2, white);
        snprintf(sBuf, sizeof sBuf, "LIVES %d", pGame->iLives);
        draw_text(pRenderer, sBuf, SCREEN_WIDTH - text_width(sBuf, 2) - 8, 8, 2, white);
        snprintf(sBuf, sizeof sBuf, "WAVE %d", pGame->iWave);
        draw_text(pRenderer, sBuf, (SCREEN_WIDTH - text_width(sBuf, 2)) / 2, 8, 2, white);

        /* Spare ships, arcade style, bottom-left */
        SDL_Color icon = { 0, 170, 190, 255 };
        for (int iI = 0; iI < pGame->iLives - 1 && iI < 8; iI++)
            draw_player_ship(pRenderer, 8.0f + iI * 16.0f, SCREEN_HEIGHT - 16.0f, icon, 1);
    } else if (pGame->eMode == MODE_INITIALS) {
        SDL_SetRenderDrawColor(pRenderer, 0, 0, 0, 255);
        SDL_Rect dim = { 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT };
        SDL_RenderFillRect(pRenderer, &dim);

        draw_initials_screen(pRenderer, pGame, iNow);
    } else {
        SDL_SetRenderDrawColor(pRenderer, 0, 0, 0, 255);
        SDL_Rect dim = { 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT };
        SDL_RenderFillRect(pRenderer, &dim);

        SDL_Color red = { 255, 60, 60, 255 };
        Uint32 iElapsed = iNow - pGame->iModeTimer;
        float fT = (float)iElapsed / GAMEOVER_ANIM_TIME;
        if (fT > 1.0f)
            fT = 1.0f;
        float fEase = fT * fT * (3.0f - 2.0f * fT);

        draw_text_spiral(pRenderer, "GAME OVER", 400, 5, red, fEase);

        if (fT >= 1.0f) {
            snprintf(sBuf, sizeof sBuf, "SCORE %d", pGame->iScore);
            draw_text_centered(pRenderer, sBuf, 500, 2, white);
            if (bBlinkOn)
                draw_text_centered(pRenderer, "PRESS SPACE", 560, 2, white);
        }
    }

    SDL_SetRenderTarget(pRenderer, NULL);

    /* Scale the frame up to the window, keeping 4:3 (letterboxed) */
    int out_w = 0, out_h = 0;
    SDL_GetRendererOutputSize(pRenderer, &out_w, &out_h);
    int dst_w = out_w;
    int dst_h = dst_w * SCREEN_HEIGHT / SCREEN_WIDTH;
    if (dst_h > out_h) {
        dst_h = out_h;
        dst_w = dst_h * SCREEN_WIDTH / SCREEN_HEIGHT;
    }
    SDL_Rect dst = { (out_w - dst_w) / 2, (out_h - dst_h) / 2, dst_w, dst_h };

    SDL_SetRenderDrawColor(pRenderer, 0, 0, 0, 255);
    SDL_RenderClear(pRenderer);
    SDL_RenderCopy(pRenderer, pGame->pTarget, NULL, &dst);
    SDL_RenderPresent(pRenderer);

    /* Status text in the window title (no font dependency yet) */
    char sTitle[128];
    if (pGame->eMode == MODE_ATTRACT)
        snprintf(sTitle, sizeof sTitle, "Galaxian  -  press Space to start");
    else if (pGame->eMode == MODE_PLAY)
        snprintf(sTitle, sizeof sTitle, "Galaxian  Score: %d  Lives: %d  Wave: %d",
                 pGame->iScore, pGame->iLives, pGame->iWave);
    else if (pGame->eMode == MODE_INITIALS)
        snprintf(sTitle, sizeof sTitle, "Galaxian  -  NEW HIGH SCORE  %d",
                 pGame->iScore);
    else
        snprintf(sTitle, sizeof sTitle, "Galaxian  GAME OVER  Score: %d", pGame->iScore);
    SDL_SetWindowTitle(pGame->pWindow, sTitle);
}

void cleanupGame(Game *pGame)
{
    if (pGame->iAudio)
        SDL_CloseAudioDevice(pGame->iAudio);
    if (pGame->pTarget)
        SDL_DestroyTexture(pGame->pTarget);
    if (pGame->pRenderer)
        SDL_DestroyRenderer(pGame->pRenderer);
    if (pGame->pWindow)
        SDL_DestroyWindow(pGame->pWindow);
    SDL_Quit();
}
