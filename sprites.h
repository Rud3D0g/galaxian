#ifndef SPRITES_H
#define SPRITES_H

/* Pixel-art sprite definitions (16-colour-style bitmaps).
 * Each row is a fixed-width string:
 *   ' ' empty, '#' body colour, '+' highlight, '.' accent */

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

#endif /* SPRITES_H */
