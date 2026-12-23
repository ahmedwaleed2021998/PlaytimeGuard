/* Playtime Guard for PS4 - Embedded runtime, elfldr, and starter images for PS4 payload.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifdef PGUARD_EMBED_IMAGES
__asm__(
    ".section .rodata,\"a\",@progbits\n"
    ".balign 16\n"
    ".globl pguard_runtime_image\n"
    "pguard_runtime_image:\n"
    ".incbin \"build/playtime_guard_runtime.elf\"\n"
    ".globl pguard_runtime_image_end\n"
    "pguard_runtime_image_end:\n"
    ".balign 16\n"
    ".globl pguard_elfldr_image\n"
    "pguard_elfldr_image:\n"
    ".incbin \".deps/elfldr/elfldr.elf\"\n"
    ".globl pguard_elfldr_image_end\n"
    "pguard_elfldr_image_end:\n"
    ".balign 16\n"
    ".globl pguard_starter_image\n"
    "pguard_starter_image:\n"
    ".incbin \"build/playtime_guard_starter.elf\"\n"
    ".globl pguard_starter_image_end\n"
    "pguard_starter_image_end:\n"
    ".previous\n"
);
#endif
