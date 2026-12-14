#include "galaxian.h"

#include <stdio.h>

int main(int iArgc, char *asArgv[])
{
    (void)iArgc;
    (void)asArgv;

    Game pGame;
    if (!initGame(&pGame)) {
        fprintf(stderr, "Failed to initialize Galaxian.\n");
        return 1;
    }

    while (pGame.bRunning) {
        handleEvents(&pGame);
        updateGame(&pGame);
        renderGame(&pGame);
        SDL_Delay(16); /* ~60 FPS */
    }

    cleanupGame(&pGame);
    return 0;
}
