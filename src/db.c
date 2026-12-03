#include "internal.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct DbImpl { int fd, poisoned; DbState state; };

static size_t find(const DbState *state, const char *key)
{
    for (size_t i = 0; i < state->stats.live_entries; ++i)
        if (strcmp(state->entries[i].key, key) == 0) return i;
    return state->stats.live_entries;
}

static DbStatus frame_valid(const unsigned char *frame, size_t length)
{
    if (length < DB_RECORD_HEADER + 5 || length > DB_MAX_FRAME ||
        fmt_u32(frame) != length || frame[5] != 0 || fmt_u32(frame + 12) != 0 ||
        (frame[4] != DB_PUT && frame[4] != DB_DELETE)) return DB_CORRUPT;
    size_t key_length = fmt_u16(frame + 6), value_length = fmt_u32(frame + 8);
    if (key_length == 0 || key_length > DB_MAX_KEY || value_length > DB_MAX_VALUE ||
        (frame[4] == DB_DELETE && value_length != 0) ||
        length != DB_RECORD_HEADER + key_length + value_length + 4 ||
        fmt_u32(frame + length - 4) != fmt_crc(frame, length - 4)) return DB_CORRUPT;
    char key[DB_MAX_KEY + 1];
    memcpy(key, frame + DB_RECORD_HEADER, key_length); key[key_length] = '\0';
    size_t checked;
    if (!fmt_key(key, &checked) || checked != key_length) return DB_CORRUPT;
    return DB_OK;
}

/* Applies an already checked frame to temporary state; no allocation or I/O. */
static DbStatus apply(DbState *state, const unsigned char *frame, size_t length)
{
    if (state->stats.history_records == DB_MAX_RECORDS) return DB_LIMIT;
    if (fmt_u64(frame + 16) != state->stats.next_sequence) return DB_CORRUPT;
    size_t key_length = fmt_u16(frame + 6), value_length = fmt_u32(frame + 8);
    char key[DB_MAX_KEY + 1];
    memcpy(key, frame + DB_RECORD_HEADER, key_length); key[key_length] = '\0';
    size_t index = find(state, key);
    if (frame[4] == DB_DELETE) {
        if (index == state->stats.live_entries) return DB_CORRUPT;
        state->stats.live_key_bytes -= key_length;
        state->stats.live_value_bytes -= state->entries[index].value_length;
        --state->stats.live_entries;
        for (size_t i = index; i < state->stats.live_entries; ++i)
            state->entries[i] = state->entries[i + 1];
        ++state->stats.delete_records;
    } else {
        if (index == state->stats.live_entries) {
            if (state->stats.live_entries == DB_MAX_ENTRIES) return DB_LIMIT;
            ++state->stats.live_entries;
            state->stats.live_key_bytes += key_length;
        } else state->stats.live_value_bytes -= state->entries[index].value_length;
        DbEntry *entry = &state->entries[index];
        memcpy(entry->key, key, key_length + 1);
        entry->offset = state->stats.file_bytes;
        entry->value_length = value_length;
        entry->sequence = state->stats.next_sequence;
        state->stats.live_value_bytes += value_length;
        ++state->stats.put_records;
    }
    ++state->stats.history_records; ++state->stats.next_sequence;
    state->stats.file_bytes += length;
    /* Exclude stored CRC bytes: including them would create a fixed CRC residue. */
    state->fingerprint = fmt_crc_update(state->fingerprint, frame, length - 4);
    return DB_OK;
}

static DbStatus replay(int fd, DbState *state)
{
    size_t size;
    DbStatus status = io_size(fd, &size);
    if (status != DB_OK) return status;
    if (size < DB_HEADER_SIZE) return DB_CORRUPT;
    unsigned char header[DB_HEADER_SIZE];
    status = io_read(fd, header, sizeof(header), 0);
    if (status != DB_OK) return status;
    if (!fmt_header_valid(header)) return DB_CORRUPT;
    memset(state, 0, sizeof(*state));
    state->stats.file_bytes = DB_HEADER_SIZE; state->stats.next_sequence = 1;
    state->fingerprint = fmt_crc_update(UINT32_MAX, header, sizeof(header) - 4);
    while (state->stats.file_bytes < size) {
        size_t offset = state->stats.file_bytes, remaining = size - offset;
        unsigned char frame[DB_MAX_FRAME];
        if (remaining < DB_RECORD_HEADER + 5) return DB_CORRUPT;
        status = io_read(fd, frame, DB_RECORD_HEADER, offset);
        if (status != DB_OK) return status;
        size_t length = fmt_u32(frame);
        if (length < DB_RECORD_HEADER + 5 || length > DB_MAX_FRAME || length > remaining)
            return DB_CORRUPT;
        status = io_read(fd, frame + DB_RECORD_HEADER, length - DB_RECORD_HEADER,
                         offset + DB_RECORD_HEADER);
        if (status != DB_OK) return status;
        status = frame_valid(frame, length);
        if (status != DB_OK) return status;
        status = apply(state, frame, length);
        if (status != DB_OK) return status;
    }
    size_t final_size;
    status = io_size(fd, &final_size);
    if (status != DB_OK) return status;
    return final_size == size ? DB_OK : DB_CHANGED;
}

static DbStatus active(Db *db)
{
    if (db == NULL || db->impl == NULL) return DB_INVALID;
    return db->impl->poisoned ? DB_POISONED : DB_OK;
}

static DbStatus refresh(Db *db, DbState *next)
{
    DbStatus status = replay(db->impl->fd, next);
    if (status == DB_OK && (next->fingerprint != db->impl->state.fingerprint ||
        next->stats.file_bytes != db->impl->state.stats.file_bytes ||
        next->stats.history_records != db->impl->state.stats.history_records)) status = DB_CHANGED;
    if (status != DB_OK) db->impl->poisoned = 1;
    return status;
}

static DbStatus begin(Db *db, const char *path, int create)
{
    if (db == NULL || db->impl != NULL || path == NULL) return DB_INVALID;
    struct DbImpl *impl = calloc(1, sizeof(*impl));
    if (impl == NULL) return DB_NO_MEMORY;
    int fd = -1, parent = -1;
    DbStatus status = io_path(path, create, &fd, &parent);
    if (status != DB_OK) { free(impl); return status; }
    impl->fd = fd;
    if (create) {
        unsigned char header[DB_HEADER_SIZE]; fmt_header(header);
        status = io_write(fd, header, sizeof(header));
        if (status == DB_OK && fsync(fd) != 0) status = DB_UNCERTAIN;
        if (status == DB_OK && fsync(parent) != 0) status = DB_UNCERTAIN;
    }
    if (status == DB_OK) status = replay(fd, &impl->state);
    if (close(parent) != 0 && status == DB_OK) status = DB_IO;
    if (status != DB_OK) { (void)close(fd); free(impl); return status; }
    db->impl = impl;
    return DB_OK;
}
DbStatus db_create(Db *db, const char *path) { return begin(db, path, 1); }
DbStatus db_open(Db *db, const char *path) { return begin(db, path, 0); }

static DbStatus mutate(Db *db, const char *key, const void *value, size_t value_length, int deleting)
{
    DbStatus status = active(db);
    if (status != DB_OK) return status;
    size_t key_length;
    if (!fmt_key(key, &key_length) || value_length > DB_MAX_VALUE ||
        (value_length != 0 && value == NULL)) return DB_INVALID;
    DbState next;
    status = refresh(db, &next);
    if (status != DB_OK) return status;
    size_t index = find(&next, key);
    if (deleting && index == next.stats.live_entries) return DB_NOT_FOUND;
    if ((!deleting && index == next.stats.live_entries && next.stats.live_entries == DB_MAX_ENTRIES) ||
        next.stats.history_records == DB_MAX_RECORDS) return DB_LIMIT;
    size_t length = DB_RECORD_HEADER + key_length + value_length + 4;
    if (length > DB_MAX_FILE - next.stats.file_bytes) return DB_LIMIT;
    unsigned char frame[DB_MAX_FRAME] = {0};
    fmt_set32(frame, (uint32_t)length); frame[4] = deleting ? DB_DELETE : DB_PUT;
    fmt_set16(frame + 6, (uint16_t)key_length); fmt_set32(frame + 8, (uint32_t)value_length);
    fmt_set64(frame + 16, next.stats.next_sequence);
    memcpy(frame + DB_RECORD_HEADER, key, key_length);
    if (value_length != 0) memcpy(frame + DB_RECORD_HEADER + key_length, value, value_length);
    fmt_set32(frame + length - 4, fmt_crc(frame, length - 4));
    status = apply(&next, frame, length);
    if (status != DB_OK) return status;
    /* Everything needed to commit is prepared before the first append attempt. */
    status = io_write(db->impl->fd, frame, length);
    if (status == DB_OK && fsync(db->impl->fd) != 0) status = DB_UNCERTAIN;
    if (status != DB_OK) { db->impl->poisoned = 1; return status; }
    db->impl->state = next;
    return DB_OK;
}
DbStatus db_put(Db *db, const char *key, const void *value, size_t length)
{ return mutate(db, key, value, length, 0); }
DbStatus db_delete(Db *db, const char *key) { return mutate(db, key, NULL, 0, 1); }

DbStatus db_get(Db *db, const char *key, void *out, size_t capacity, size_t *length)
{
    DbStatus status = active(db);
    if (status != DB_OK) return status;
    size_t key_length;
    if (!fmt_key(key, &key_length) || length == NULL) return DB_INVALID;
    size_t index = find(&db->impl->state, key);
    if (index == db->impl->state.stats.live_entries) return DB_NOT_FOUND;
    const DbEntry *entry = &db->impl->state.entries[index];
    if (capacity < entry->value_length) return DB_BUFFER;
    if (entry->value_length != 0 && out == NULL) return DB_INVALID;
    size_t size;
    status = io_size(db->impl->fd, &size);
    if (status == DB_OK && size != db->impl->state.stats.file_bytes) status = DB_CHANGED;
    unsigned char frame[DB_MAX_FRAME];
    size_t frame_length = DB_RECORD_HEADER + key_length + entry->value_length + 4;
    if (status == DB_OK) status = io_read(db->impl->fd, frame, frame_length, entry->offset);
    if (status == DB_OK) status = frame_valid(frame, frame_length);
    if (status == DB_OK && (frame[4] != DB_PUT || fmt_u64(frame + 16) != entry->sequence ||
        fmt_u16(frame + 6) != key_length || fmt_u32(frame + 8) != entry->value_length ||
        memcmp(frame + DB_RECORD_HEADER, key, key_length) != 0)) status = DB_CHANGED;
    if (status != DB_OK) { db->impl->poisoned = 1; return status; }
    if (entry->value_length != 0) memcpy(out, frame + DB_RECORD_HEADER + key_length, entry->value_length);
    *length = entry->value_length;
    return DB_OK;
}

DbStatus db_list(Db *db, DbItem *out, size_t capacity, size_t *count)
{
    DbStatus status = active(db);
    if (status != DB_OK) return status;
    size_t n = db->impl->state.stats.live_entries;
    if (count == NULL || (n != 0 && out == NULL)) return DB_INVALID;
    if (capacity < n) return DB_BUFFER;
    for (size_t i = 0; i < n; ++i) {
        const DbEntry *entry = &db->impl->state.entries[i];
        DbItem item = {0};
        memcpy(item.key, entry->key, strlen(entry->key) + 1);
        item.value_length = entry->value_length; item.sequence = entry->sequence;
        size_t j = i;
        while (j != 0 && strcmp(out[j - 1].key, item.key) > 0) { out[j] = out[j - 1]; --j; }
        out[j] = item;
    }
    *count = n;
    return DB_OK;
}
DbStatus db_stats(Db *db, DbStats *out)
{
    DbStatus status = active(db);
    if (status != DB_OK) return status;
    if (out == NULL) return DB_INVALID;
    *out = db->impl->state.stats;
    return DB_OK;
}
DbStatus db_close(Db *db)
{
    if (db == NULL) return DB_INVALID;
    if (db->impl == NULL) return DB_OK;
    struct DbImpl *impl = db->impl;
    db->impl = NULL;
    int result = close(impl->fd); /* Consumed once, even if close reports EINTR. */
    free(impl);
    return result == 0 ? DB_OK : DB_IO;
}
