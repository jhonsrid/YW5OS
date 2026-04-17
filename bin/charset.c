/*
 * charset - Print all 256 VGA codepage 437 characters.
 *
 * The IBM PC VGA character ROM contains a glyph for every byte
 * value from 0x00 to 0xFF. This program lays them out in a 16x16
 * grid with hex row/column labels, similar to the classic CP437
 * code page chart.
 *
 * Bytes that the kernel console interprets as control characters
 * (\b \r \n \f) would break the grid layout, so they're rendered
 * as a placeholder dot. Everything else (including the bell, tab,
 * and the upper-half box-drawing glyphs) is sent through as a raw
 * VGA character cell.
 */

#include "ulib.h"

static void put_glyph(int c)
{
    if (c == '\b' || c == '\r' || c == '\n' || c == '\f') {
        write(1, ".", 1);
    } else {
        unsigned char ch = (unsigned char)c;
        write(1, &ch, 1);
    }
}

int main(int argc, char **argv)
{
    (void)argc; (void)argv;

    printf("VGA Code Page 437\n\n");

    printf("    ");
    for (int col = 0; col < 16; col++)
        printf(" %x", col);
    printf("\n");

    printf("    ");
    for (int col = 0; col < 16; col++)
        printf("--");
    printf("\n");

    for (int row = 0; row < 16; row++) {
        printf("%x0: ", row);
        for (int col = 0; col < 16; col++) {
            write(1, " ", 1);
            put_glyph(row * 16 + col);
        }
        write(1, "\n", 1);
    }

    return 0;
}
