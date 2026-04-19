/*
 * lz4pack.c - Extract raw LZ4 block data from an LZ4 frame file
 *             and prepend a simple header for the bootloader.
 *
 * Usage: lz4pack <input.lz4> <original_size> <output.bin>
 *
 * Output format:
 *   uint32 magic      = 0x4C5A3421 ("LZ4!")
 *   uint32 orig_size  = uncompressed size in bytes
 *   uint32 comp_size  = compressed block size in bytes
 *   uint8  data[]     = raw LZ4 block data
 *
 * Host-side build tool only (not compiled for i486).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

int main(int argc, char *argv[])
{
    if (argc != 4) {
        fprintf(stderr, "usage: lz4pack <input.lz4> <orig_size> <output>\n");
        return 1;
    }

    uint32_t orig_size = atoi(argv[2]);

    FILE *fin = fopen(argv[1], "rb");
    if (!fin) { perror(argv[1]); return 1; }

    /* Read the LZ4 frame header:
       4 bytes magic (0x04224D18)
       1 byte  FLG
       1 byte  BD
       [8 bytes content size if FLG bit 3 set]
       1 byte  header checksum
       Then: 4 bytes block size + block data
       End:   4 bytes end mark (0) + optional 4 bytes content checksum */

    uint8_t hdr[32];
    if (fread(hdr, 1, 7, fin) != 7) {
        fprintf(stderr, "lz4pack: short header\n");
        return 1;
    }

    /* Check LZ4 magic */
    if (hdr[0] != 0x04 || hdr[1] != 0x22 || hdr[2] != 0x4D || hdr[3] != 0x18) {
        fprintf(stderr, "lz4pack: not an LZ4 file\n");
        return 1;
    }

    int skip = 7;  /* magic(4) + FLG(1) + BD(1) + checksum(1) */
    if (hdr[4] & 0x08) {
        /* Content size present -- skip 8 more bytes */
        fread(hdr + 7, 1, 8, fin);
        skip += 8;
    }

    /* Read block size (4 bytes, little-endian) */
    uint8_t bsz[4];
    if (fread(bsz, 1, 4, fin) != 4) {
        fprintf(stderr, "lz4pack: no block header\n");
        return 1;
    }
    uint32_t block_size = bsz[0] | (bsz[1] << 8) | (bsz[2] << 16) | (bsz[3] << 24);
    block_size &= 0x7FFFFFFF;  /* clear "uncompressed" flag if set */

    /* Read the raw block data */
    uint8_t *data = malloc(block_size);
    if (!data || fread(data, 1, block_size, fin) != block_size) {
        fprintf(stderr, "lz4pack: short block (expected %u bytes)\n", block_size);
        return 1;
    }
    fclose(fin);

    /* Write output: our simple header + raw LZ4 block */
    FILE *fout = fopen(argv[3], "wb");
    if (!fout) { perror(argv[3]); return 1; }

    uint32_t magic = 0x4C5A3421;  /* "LZ4!" */
    fwrite(&magic, 4, 1, fout);
    fwrite(&orig_size, 4, 1, fout);
    fwrite(&block_size, 4, 1, fout);
    fwrite(data, 1, block_size, fout);
    fclose(fout);

    fprintf(stderr, "lz4pack: %u -> %u bytes (%.1f%%)\n",
            orig_size, block_size, block_size * 100.0 / orig_size);
    free(data);
    return 0;
}
