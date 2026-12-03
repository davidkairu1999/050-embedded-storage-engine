#ifndef PROJECT100_DB_H
#define PROJECT100_DB_H
#include <stddef.h>
#include <stdint.h>
#define DB_MAX_KEY 64U
#define DB_MAX_VALUE 1024U
#define DB_MAX_ENTRIES 256U
#define DB_MAX_RECORDS 4096U
#define DB_MAX_FILE 4194304U
#define DB_HEADER_SIZE 32U
#define DB_RECORD_HEADER 24U
#define DB_MAX_PATH 1024U

typedef enum {
    DB_OK = 0, DB_INVALID, DB_NOT_FOUND, DB_EXISTS, DB_LIMIT, DB_BUFFER,
    DB_BUSY, DB_IO, DB_CORRUPT, DB_CHANGED, DB_UNCERTAIN, DB_POISONED, DB_NO_MEMORY
} DbStatus;
struct DbImpl;
/* Zero-initialize; single owner, not thread-safe; never copy a live handle. */
typedef struct { struct DbImpl *impl; } Db;
typedef struct { char key[DB_MAX_KEY + 1]; size_t value_length; uint64_t sequence; } DbItem;
typedef struct {
    size_t live_entries, history_records, put_records, delete_records;
    size_t live_key_bytes, live_value_bytes, file_bytes;
    uint64_t next_sequence;
} DbStats;
DbStatus db_create(Db *db, const char *path);
DbStatus db_open(Db *db, const char *path);
DbStatus db_put(Db *db, const char *key, const void *value, size_t length);
DbStatus db_get(Db *db, const char *key, void *out, size_t capacity, size_t *length);
DbStatus db_delete(Db *db, const char *key);
DbStatus db_list(Db *db, DbItem *out, size_t capacity, size_t *count);
DbStatus db_stats(Db *db, DbStats *out);
/* Always consumes the handle; close errors return DB_IO, with no blind retry. */
DbStatus db_close(Db *db);
#endif
