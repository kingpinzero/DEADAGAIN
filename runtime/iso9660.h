#pragma once
#include <stdint.h>
typedef struct { char name[64]; uint32_t lba, size; int dir; } iso_entry_t;
extern int iso_ok;
int iso_open_image(const char *path, int raw);
int iso_lookup(const char *path, iso_entry_t *out);
int iso_dir_entry(const iso_entry_t *dir, int index, int (*match)(const char *), iso_entry_t *out);
uint32_t iso_pread(const iso_entry_t *f, uint32_t pos, uint8_t *dst, uint32_t n);
