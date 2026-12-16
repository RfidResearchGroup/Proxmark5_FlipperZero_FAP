#ifndef SAVED_TAG_READ_H
#define SAVED_TAG_READ_H

#include <furi.h>
#include "pm3_cmd.h"

typedef enum {
    SavedTagHf14a,
    SavedTagHitag2,
    SavedTagT5577,
} SavedTagType;

#define SAVED_HITAG2_BLOCKS      8
#define SAVED_HITAG2_BLOCK_BYTES (SAVED_HITAG2_BLOCKS * 4)

typedef struct {
    uint32_t uid;
    bool has_blocks; // true when the full page dump below is populated
    uint8_t blocks[SAVED_HITAG2_BLOCK_BYTES]; // Hitag2 pages 0-7
} SavedHitag2;

typedef struct {
    SavedTagType type;
    union {
        iso14a_card_select_t hf14a;
        SavedHitag2 hitag2;
        uint8_t t5577_config[4];
    };
} SavedTagRead;

void saved_tag_read_save(const SavedTagRead* tag);
bool saved_tag_read_browse(FuriString* text);

#endif
