#ifndef GALAXIAN_H
#define GALAXIAN_H

#include <SDL2/SDL.h>
#include <stdbool.h>

#define SCREEN_WIDTH 768
#define SCREEN_HEIGHT 1024
#define MAX_SCALE 4
#define DEFAULT_SCALE 3

#define MAX_ALIENS 64
#define MAX_BULLETS 24
#define MAX_ENEMY_BULLETS 24
#define MAX_EXPLOSIONS 16
#define MAX_VOICES 8
#define MAX_STARS 96
#define MAX_HIGHSCORES 10

typedef enum {
    ALIEN_BLUE,
    ALIEN_PURPLE,
    ALIEN_RED,
    ALIEN_FLAGSHIP
} AlienType;

typedef struct {
    AlienType iType;
    int iRow, iCol;
    float fX, fY;
    bool bActive;
    bool bDiving;
    bool bReturning;
    float fDiveT;           /* 0..1 progress of the dive */
    float fDiveDuration;    /* seconds */
    float fDiveX0, fDiveY0;
    float fDiveTargetX;
    float fDiveSwing;       /* -1 or +1, direction of the S-curve */

    int iEscortLead;        /* index of the flagship this alien escorts, or -1 */
    float fEscortSide;      /* -1 left, +1 right while escorting */
    int iEscortsAtDive;    /* flagship: escorts that joined this dive */
    int iEscortsAlive;      /* flagship: escorts still alive */

    Uint32 iNextShot;
} Alien;

typedef struct {
    float fX, fY, fVx, fVy;
    bool bActive;
    bool bEnemy;
} Bullet;

typedef struct {
    float fX, fY;
    Uint32 iStart;
    bool bActive;
    bool bBig;
} Explosion;

typedef struct {
    bool bActive;
    float fPhase;
    float fFreq;
    float fFreqEnd;
    float fDuration;
    float fElapsed;
    float fVolume;
    int iType;          /* 0 = square, 1 = noise */
    bool bSustain;      /* hold volume steady instead of decaying */
    Uint32 iNoiseState;
} Voice;

typedef struct {
    float fX, fY;
    float fSpeed;
    int iSize;
    SDL_Color color;
} Star;

typedef struct {
    char sInitials[4];
    int iScore;
} HighScore;

typedef enum {
    MODE_ATTRACT,
    MODE_PLAY,
    MODE_GAMEOVER,
    MODE_INITIALS
} GameMode;

typedef struct {
    SDL_Window *pWindow;
    SDL_Renderer *pRenderer;
    SDL_Texture *pTarget;    /* low-res render target, scaled up on present */
    int iScale;
    bool bFullscreen;
    bool bRunning;

    GameMode eMode;
    Uint32 iModeTimer;
    bool bStarting;      /* attract: title spinning out before play begins */
    Uint32 iTitleAnim;  /* attract: when the title started spinning in */

    float fPlayerX;
    bool bPlayerAlive;
    bool bPlayerExploding;
    Uint32 iPlayerExplodeStart;
    Uint32 iInvulnUntil;
    int iLives;

    Alien aAliens[MAX_ALIENS];
    int iAlienCount;
    float fFormationX;
    int iFormationDir;
    float fFormationSpeed;
    bool bMelee;
    Uint32 iNextDive;
    int iWave;

    Bullet aBullets[MAX_BULLETS];
    Bullet aEnemyBullets[MAX_ENEMY_BULLETS];
    Explosion aExplosions[MAX_EXPLOSIONS];
    Star aStars[MAX_STARS];

    SDL_AudioDeviceID iAudio;
    Voice aVoices[MAX_VOICES];
    bool bSwarmOn;
    int iSwarmTones;
    float fSwarmLfo;
    float fSwarmRate;
    float afSwarmPhase[3];

    int iScore;
    int iNextExtraLife;

    HighScore aHighScores[MAX_HIGHSCORES];
    bool bShowHighScores;   /* attract mode: table interleaved with the demo */
    Uint32 iAttractTimer;
    char sInitials[4];
    int iInitialSlot;
    int iLetter;
    float fRingPos;         /* smoothly animated ring position */
} Game;

bool initGame(Game *pGame);
void handleEvents(Game *pGame);
void updateGame(Game *pGame);
void renderGame(Game *pGame);
void cleanupGame(Game *pGame);

#endif /* GALAXIAN_H */
