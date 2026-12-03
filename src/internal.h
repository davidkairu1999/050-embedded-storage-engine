#ifndef PROJECT100_DB_INTERNAL_H
#define PROJECT100_DB_INTERNAL_H
#include "db.h"
#include <stdint.h>
#define DB_MAX_FRAME (DB_RECORD_HEADER + DB_MAX_KEY + DB_MAX_VALUE + 4U)
#define DB_PUT 1U
#define DB_DELETE 2U
typedef struct {
    char key[DB_MAX_KEY + 1];
    size_t offset, value_length;
    uint64_t sequence;
} DbEntry;
typedef struct {
    DbEntry entries[DB_MAX_ENTRIES];
    DbStats stats;
    uint32_t fingerprint;
} DbState;
uint16_t fmt_u16(const unsigned char *p);
uint32_t fmt_u32(const unsigned char *p);
uint64_t fmt_u64(const unsigned char *p);
void fmt_set16(unsigned char *p, uint16_t value);
void fmt_set32(unsigned char *p, uint32_t value);
void fmt_set64(unsigned char *p, uint64_t value);
uint32_t fmt_crc_update(uint32_t crc, const unsigned char *data, size_t length);
uint32_t fmt_crc(const unsigned char *data, size_t length);
int fmt_key(const char *key, size_t *length);
void fmt_header(unsigned char *out);
int fmt_header_valid(const unsigned char *header);
DbStatus io_path(const char *path, int create, int *fd, int *parent);
DbStatus io_read(int fd, void *out, size_t length, size_t offset);
DbStatus io_write(int fd, const void *data, size_t length);
DbStatus io_size(int fd, size_t *size);
#endif
