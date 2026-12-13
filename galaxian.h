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

typedef enum {
    ALIEN_BLUE,
    ALIEN_PURPLE,
    ALIEN_RED,
    ALIEN_FLAGSHIP
} AlienType;

typedef struct {
    AlienType type;
    int row, col;
    float x, y;
    bool active;
    bool diving;
    bool returning;
    float dive_t;           /* 0..1 progress of the dive */
    float dive_duration;    /* seconds */
    float dive_x0, dive_y0;
    float dive_target_x;
    float dive_swing;       /* -1 or +1, direction of the S-curve */

    int escort_lead;        /* index of the flagship this alien escorts, or -1 */
    float escort_side;      /* -1 left, +1 right while escorting */
    int escorts_at_dive;    /* flagship: escorts that joined this dive */
    int escorts_alive;      /* flagship: escorts still alive */

    Uint32 next_shot;
} Alien;

typedef struct {
    float x, y, vx, vy;
    bool active;
    bool enemy;
} Bullet;

typedef struct {
    float x, y;
    Uint32 start;
    bool active;
    bool big;
} Explosion;

typedef struct {
    bool active;
    float phase;
    float freq;
    float freq_end;
    float duration;
    float elapsed;
    float volume;
    int type;          /* 0 = square, 1 = noise */
    bool sustain;      /* hold volume steady instead of decaying */
    Uint32 noise_state;
} Voice;

typedef enum {
    MODE_ATTRACT,
    MODE_PLAY,
    MODE_GAMEOVER
} GameMode;

typedef struct {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *target;    /* low-res render target, scaled up on present */
    int scale;
    bool fullscreen;
    bool running;

    GameMode mode;
    Uint32 mode_timer;
    bool starting;      /* attract: title spinning out before play begins */
    Uint32 title_anim;  /* attract: when the title started spinning in */

    float player_x;
    bool player_alive;
    bool player_exploding;
    Uint32 player_explode_start;
    Uint32 invuln_until;
    int lives;

    Alien aliens[MAX_ALIENS];
    int alien_count;
    float formation_x;
    int formation_dir;
    float formation_speed;
    bool melee;
    Uint32 next_dive;
    int wave;

    Bullet bullets[MAX_BULLETS];
    Bullet enemy_bullets[MAX_ENEMY_BULLETS];
    Explosion explosions[MAX_EXPLOSIONS];

    SDL_AudioDeviceID audio;
    Voice voices[MAX_VOICES];
    bool swarm_on;
    int swarm_tones;
    float swarm_lfo;
    float swarm_rate;
    float swarm_phase[3];

    int score;
    int next_extra_life;
} Game;

bool initGame(Game *game);
void handleEvents(Game *game);
void updateGame(Game *game);
void renderGame(Game *game);
void cleanupGame(Game *game);

#endif /* GALAXIAN_H */
