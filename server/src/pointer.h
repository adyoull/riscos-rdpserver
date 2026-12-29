/* RDPServer: the pointer shape sent to the client.
   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#ifndef RDPS_POINTER_H
#define RDPS_POINTER_H

#define PTR_SIZE 32

/* An arrow (black, white inside), hot spot at its tip, in the form
   [MS-RDPBCGR] TS_COLORPOINTERATTRIBUTE takes: 24 bpp XOR data and a
   1 bpp AND mask (1: transparent), both bottom row first. */
void pointer_arrow (unsigned char xor_data[PTR_SIZE * PTR_SIZE * 3],
                    unsigned char and_mask[PTR_SIZE * PTR_SIZE / 8],
                    int *hot_x, int *hot_y);

/* RISC OS's pointer (platform.h's plat_pointer) in the same form: put at
   the top left, halved (and halved again) if it's more than PTR_SIZE
   across, hot spot moved to match. */
/* 1 if two plat_pointers (platform.h) show the same: hidden both, or the
   same shape, size, hot spot, colours and pixels. */
int pointer_same (const void *a, const void *b);
void pointer_from_riscos (const void *plat_ptr,
                          unsigned char xor_data[PTR_SIZE * PTR_SIZE * 3],
                          unsigned char and_mask[PTR_SIZE * PTR_SIZE / 8],
                          int *hot_x, int *hot_y);

#endif
