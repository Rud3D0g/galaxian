#include "galaxian.h"

#include <stdio.h>

int main(int argc, char *argv[])
{
    (void)argc;
    (void)argv;

    Game game;
    if (!initGame(&game)) {
        fprintf(stderr, "Failed to initialize Galaxian.\n");
        return 1;
    }

    while (game.running) {
        handleEvents(&game);
        updateGame(&game);
        renderGame(&game);
        SDL_Delay(16); /* ~60 FPS */
    }

    cleanupGame(&game);
    return 0;
}
