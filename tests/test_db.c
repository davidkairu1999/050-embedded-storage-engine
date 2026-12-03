#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif
#include "db.h"
#include "faults.h"
#include "../src/internal.h"
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static size_t cases, checks, serial;
static char scratch[PATH_MAX];
#define CHECK(expression) do { ++checks; if (!(expression)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expression); exit(1); \
} } while (0)
static void cleanup_directory(const char *path)
{
    DIR *directory = opendir(path); if (directory == NULL) return;
    struct dirent *entry;
    while ((entry = readdir(directory)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        char child[PATH_MAX];
        int length = snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
        if (length < 0 || (size_t)length >= sizeof(child)) continue;
        struct stat st;
        if (lstat(child, &st) == 0 && S_ISDIR(st.st_mode)) cleanup_directory(child);
        else (void)unlink(child); /* Never follow links from this owned scratch tree. */
    }
    (void)closedir(directory); (void)rmdir(path);
}
static void cleanup(void) { if (scratch[0] != '\0') cleanup_directory(scratch); }
static void path(char *out)
{
    int length = snprintf(out, DB_MAX_PATH + 1, "%s/file%zu.db", scratch, ++serial);
    CHECK(length > 0 && length <= (int)DB_MAX_PATH);
}
static void clean_resources(void)
{
    FaultStats stats = fault_stats(); CHECK(stats.allocations == 0 && stats.descriptors == 0);
}
static void close_db(Db *db) { CHECK(db_close(db) == DB_OK && db->impl == NULL); clean_resources(); }
static void put16(unsigned char *p, uint16_t value)
{ for (size_t i = 0; i < 2; ++i) p[i] = (unsigned char)(value >> (8 * i)); }
static void put32(unsigned char *p, uint32_t value)
{ for (size_t i = 0; i < 4; ++i) p[i] = (unsigned char)(value >> (8 * i)); }
static void put64(unsigned char *p, uint64_t value)
{ for (size_t i = 0; i < 8; ++i) p[i] = (unsigned char)(value >> (8 * i)); }
static uint32_t reference_crc(const unsigned char *data, size_t length)
{
    uint32_t crc = UINT32_MAX;
    for (size_t i = 0; i < length; ++i) {
        crc ^= data[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc & 1U) ? (crc >> 1) ^ UINT32_C(0xedb88320) : crc >> 1;
    }
    return crc ^ UINT32_MAX;
}
static size_t header(unsigned char *data)
{
    memset(data, 0, 32); memcpy(data, "P100DB01", 8);
    put32(data + 8, 1); put32(data + 12, 32); put32(data + 28, reference_crc(data, 28));
    return 32;
}
static size_t frame(unsigned char *data, size_t offset, const char *key, const void *value,
                    size_t length, unsigned operation, uint64_t sequence)
{
    size_t key_length = strlen(key), total = 28 + key_length + length;
    unsigned char *record = data + offset; memset(record, 0, total);
    put32(record, (uint32_t)total); record[4] = (unsigned char)operation;
    put16(record + 6, (uint16_t)key_length); put32(record + 8, (uint32_t)length);
    put64(record + 16, sequence); memcpy(record + 24, key, key_length);
    if (length != 0) memcpy(record + 24 + key_length, value, length);
    put32(record + total - 4, reference_crc(record, total - 4));
    return offset + total;
}
static void write_fixture(const char *name, const unsigned char *bytes, size_t length)
{
    int fd = open(name, O_WRONLY | O_CREAT | O_TRUNC, 0600); CHECK(fd >= 0);
    size_t offset = 0;
    while (offset < length) { ssize_t wrote = write(fd, bytes + offset, length - offset); CHECK(wrote > 0); offset += (size_t)wrote; }
    CHECK(close(fd) == 0);
}
static unsigned char *file_bytes(const char *name, size_t *length)
{
    int fd = open(name, O_RDONLY); CHECK(fd >= 0); struct stat st; CHECK(fstat(fd, &st) == 0 && st.st_size >= 0);
    *length = (size_t)st.st_size; unsigned char *bytes = malloc(*length == 0 ? 1 : *length); CHECK(bytes != NULL);
    size_t offset = 0;
    while (offset < *length) { ssize_t got = read(fd, bytes + offset, *length - offset); CHECK(got > 0); offset += (size_t)got; }
    CHECK(close(fd) == 0); return bytes;
}
static void file_is(const char *name, const unsigned char *expected, size_t length)
{
    size_t actual_length; unsigned char *actual = file_bytes(name, &actual_length);
    CHECK(actual_length == length && memcmp(actual, expected, length) == 0); free(actual);
}
static DbStats stats_of(Db *db) { DbStats stats; CHECK(db_stats(db, &stats) == DB_OK); return stats; }
static void value_is(Db *db, const char *key, const void *expected, size_t length)
{
    unsigned char value[DB_MAX_VALUE]; size_t obtained = SIZE_MAX;
    CHECK(db_get(db, key, value, sizeof(value), &obtained) == DB_OK);
    CHECK(obtained == length && (length == 0 || memcmp(value, expected, length) == 0));
}
static void rejected_file(const char *name, const unsigned char *bytes, size_t length)
{
    write_fixture(name, bytes, length); Db db = {0}; fault_reset();
    DbStatus status = db_open(&db, name);
    CHECK(status == DB_CORRUPT || status == DB_LIMIT); CHECK(db.impl == NULL);
    file_is(name, bytes, length); clean_resources();
}
static void poisoned(Db *db)
{
    unsigned char output[8], saved[8]; memset(output, 0xa5, sizeof(output)); memcpy(saved, output, sizeof(output));
    size_t length = 99, count = 99; DbStats stats, old_stats; DbItem items[1], old_items[1];
    memset(&stats, 0xa5, sizeof(stats)); memcpy(&old_stats, &stats, sizeof(stats));
    memset(items, 0xa5, sizeof(items)); memcpy(old_items, items, sizeof(items));
    CHECK(db_get(db, "key", output, sizeof(output), &length) == DB_POISONED);
    CHECK(length == 99 && memcmp(output, saved, sizeof(output)) == 0);
    CHECK(db_put(db, "key", "new", 3) == DB_POISONED && db_delete(db, "key") == DB_POISONED);
    CHECK(db_list(db, items, 1, &count) == DB_POISONED && count == 99 && memcmp(items, old_items, sizeof(items)) == 0);
    CHECK(db_stats(db, &stats) == DB_POISONED && memcmp(&stats, &old_stats, sizeof(stats)) == 0);
}

static void known_crc_and_independent_replay(void)
{
    CHECK(reference_crc((const unsigned char *)"123456789", 9) == UINT32_C(0xcbf43926));
    CHECK(fmt_crc((const unsigned char *)"123456789", 9) == UINT32_C(0xcbf43926));
    unsigned char bytes[1024]; size_t length = header(bytes);
    const unsigned char binary[] = {0, 0xff, 0x41, 0x0a};
    length = frame(bytes, length, "z", "old", 3, 1, 1);
    length = frame(bytes, length, "a", NULL, 0, 1, 2);
    length = frame(bytes, length, "z", binary, sizeof(binary), 1, 3);
    length = frame(bytes, length, "gone", "x", 1, 1, 4);
    length = frame(bytes, length, "gone", NULL, 0, 2, 5);
    char name[DB_MAX_PATH + 1]; path(name); write_fixture(name, bytes, length);
    Db db = {0}; fault_reset(); CHECK(db_open(&db, name) == DB_OK);
    value_is(&db, "a", NULL, 0); value_is(&db, "z", binary, sizeof(binary));
    unsigned char output[8]; size_t out = 99; CHECK(db_get(&db, "gone", output, sizeof(output), &out) == DB_NOT_FOUND && out == 99);
    DbItem items[4]; size_t count = 0; CHECK(db_list(&db, items, 4, &count) == DB_OK && count == 2);
    CHECK(strcmp(items[0].key, "a") == 0 && items[0].sequence == 2 && items[0].value_length == 0);
    CHECK(strcmp(items[1].key, "z") == 0 && items[1].sequence == 3 && items[1].value_length == 4);
    DbStats stats = stats_of(&db);
    CHECK(stats.history_records == 5 && stats.put_records == 4 && stats.delete_records == 1 && stats.next_sequence == 6);
    CHECK(stats.live_entries == 2 && stats.live_key_bytes == 2 && stats.live_value_bytes == 4 && stats.file_bytes == length);
    close_db(&db); file_is(name, bytes, length);
}

static void binary_crud_buffers_and_exclusive_create(void)
{
    char name[DB_MAX_PATH + 1]; path(name); Db db = {0}; fault_reset();
    CHECK(db_create(&db, name) == DB_OK);
    CHECK(fault_stats().calls[FAULT_SYNC] == 2 && fault_stats().allocations == 1);
    DbStats initial = stats_of(&db); CHECK(initial.file_bytes == 32 && initial.next_sequence == 1);
    const unsigned char binary[] = {0, 1, 0xff, 0x80, 0x0a};
    CHECK(db_put(&db, "key", binary, sizeof(binary)) == DB_OK);
    CHECK(db_put(&db, "empty", NULL, 0) == DB_OK);
    value_is(&db, "key", binary, sizeof(binary)); value_is(&db, "empty", NULL, 0);
    unsigned char output[2] = {0xa5, 0xa5}; size_t length = 99;
    CHECK(db_get(&db, "key", output, sizeof(output), &length) == DB_BUFFER);
    CHECK(length == 99 && output[0] == 0xa5 && output[1] == 0xa5);
    DbItem items[1], before[1]; memset(items, 0xa5, sizeof(items)); memcpy(before, items, sizeof(items));
    size_t count = 99; CHECK(db_list(&db, items, 1, &count) == DB_BUFFER);
    CHECK(count == 99 && memcmp(items, before, sizeof(items)) == 0);
    size_t saved_length; unsigned char *saved = file_bytes(name, &saved_length);
    CHECK(db_delete(&db, "missing") == DB_NOT_FOUND); file_is(name, saved, saved_length);
    Db another = {0}; CHECK(db_create(&another, name) == DB_EXISTS && another.impl == NULL); file_is(name, saved, saved_length);
    free(saved);
    CHECK(db_put(&db, "key", "replace", 7) == DB_OK && db_delete(&db, "empty") == DB_OK);
    close_db(&db); CHECK(db_open(&db, name) == DB_OK); value_is(&db, "key", "replace", 7);
    CHECK(stats_of(&db).live_entries == 1); close_db(&db);
    CHECK(db_close(&db) == DB_OK);
}

static void every_prefix_and_corrupt_superseded_history(void)
{
    char name[DB_MAX_PATH + 1]; path(name); unsigned char bytes[512]; size_t lengths[4];
    lengths[0] = header(bytes); lengths[1] = frame(bytes, lengths[0], "key", "old", 3, 1, 1);
    lengths[2] = frame(bytes, lengths[1], "key", "new", 3, 1, 2);
    lengths[3] = frame(bytes, lengths[2], "key", NULL, 0, 2, 3);
    for (size_t prefix = 0; prefix <= lengths[3]; ++prefix) {
        int valid = 0; for (size_t i = 0; i < 4; ++i) if (prefix == lengths[i]) valid = 1;
        if (!valid) rejected_file(name, bytes, prefix);
        else {
            write_fixture(name, bytes, prefix); Db db = {0}; fault_reset(); CHECK(db_open(&db, name) == DB_OK);
            close_db(&db); file_is(name, bytes, prefix);
        }
    }
    bytes[32 + 24 + 3] ^= 1; /* A superseded and then deleted value still must validate. */
    rejected_file(name, bytes, lengths[3]);
    bytes[32 + 24 + 3] ^= 1; bytes[lengths[3]] = 0;
    rejected_file(name, bytes, lengths[3] + 1);
}

static void argument_and_key_value_boundaries(void)
{
    Db db = {0}; DbStats stats; unsigned char output[DB_MAX_VALUE]; size_t length = 99;
    CHECK(db_close(NULL) == DB_INVALID && db_close(&db) == DB_OK);
    CHECK(db_create(NULL, "unused") == DB_INVALID && db_open(&db, NULL) == DB_INVALID);
    CHECK(db_put(&db, "key", NULL, 0) == DB_INVALID && db_delete(&db, "key") == DB_INVALID);
    CHECK(db_get(&db, "key", output, sizeof(output), &length) == DB_INVALID && length == 99);
    CHECK(db_list(&db, NULL, 0, &length) == DB_INVALID && db_stats(&db, &stats) == DB_INVALID);
    char name[DB_MAX_PATH + 1]; path(name); fault_reset(); CHECK(db_create(&db, name) == DB_OK);
    struct DbImpl *owned = db.impl;
    CHECK(db_open(&db, name) == DB_INVALID && db_create(&db, name) == DB_INVALID && db.impl == owned);
    char key[DB_MAX_KEY + 2]; memset(key, 'a', DB_MAX_KEY); key[DB_MAX_KEY] = '\0';
    memset(output, 0x49, sizeof(output));
    CHECK(db_put(&db, key, output, sizeof(output)) == DB_OK); value_is(&db, key, output, sizeof(output));
    size_t saved_length; unsigned char *saved = file_bytes(name, &saved_length);
    key[DB_MAX_KEY] = 'a'; key[DB_MAX_KEY + 1] = '\0';
    CHECK(db_put(&db, key, "x", 1) == DB_INVALID);
    const char *bad[] = {"", "space key", "a/b", "a\\b", "a\n", "\x80"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        CHECK(db_put(&db, bad[i], "x", 1) == DB_INVALID && db_delete(&db, bad[i]) == DB_INVALID);
        CHECK(db_get(&db, bad[i], output, sizeof(output), &length) == DB_INVALID && length == 99);
    }
    CHECK(db_put(&db, NULL, NULL, 0) == DB_INVALID);
    CHECK(db_put(&db, "key", NULL, 1) == DB_INVALID);
    CHECK(db_put(&db, "key", output, DB_MAX_VALUE + 1) == DB_INVALID);
    CHECK(db_put(&db, "key", output, SIZE_MAX) == DB_INVALID);
    key[DB_MAX_KEY] = '\0';
    CHECK(db_get(&db, key, NULL, DB_MAX_VALUE, &length) == DB_INVALID);
    CHECK(db_get(&db, key, output, sizeof(output), NULL) == DB_INVALID);
    CHECK(db_list(&db, NULL, DB_MAX_ENTRIES, &length) == DB_INVALID);
    CHECK(db_stats(&db, NULL) == DB_INVALID);
    file_is(name, saved, saved_length); free(saved); close_db(&db);
    char too_long[DB_MAX_PATH + 2]; memset(too_long, 'a', sizeof(too_long)); too_long[sizeof(too_long) - 1] = '\0';
    CHECK(db_open(&db, too_long) == DB_INVALID); clean_resources();
}

static void malformed_headers_frames_and_sequences(void)
{
    unsigned char base[512], bytes[512]; size_t length = header(base);
    length = frame(base, length, "key", "value", 5, 1, 1);
    char name[DB_MAX_PATH + 1]; path(name);
    const size_t header_offsets[] = {0, 8, 12, 16, 24};
    for (size_t i = 0; i < sizeof(header_offsets) / sizeof(header_offsets[0]); ++i) {
        memcpy(bytes, base, length); bytes[header_offsets[i]] ^= 1;
        put32(bytes + 28, reference_crc(bytes, 28)); rejected_file(name, bytes, length);
    }
    memcpy(bytes, base, length); bytes[28] ^= 1; rejected_file(name, bytes, length);
    for (size_t offset = 4; offset <= 16; ++offset) {
        if (offset == 7 || offset == 9 || offset == 10 || offset == 11 || offset == 13 || offset == 14 || offset == 15) continue;
        memcpy(bytes, base, length);
        if (offset == 4) bytes[32 + offset] = 3;
        else if (offset == 6) put16(bytes + 32 + offset, 0);
        else if (offset == 8) put32(bytes + 32 + offset, DB_MAX_VALUE + 1);
        else if (offset == 16) put64(bytes + 32 + offset, 2);
        else bytes[32 + offset] = 1;
        put32(bytes + length - 4, reference_crc(bytes + 32, length - 36)); rejected_file(name, bytes, length);
    }
    const uint32_t totals[] = {0, 27, UINT32_MAX};
    for (size_t i = 0; i < 3; ++i) {
        memcpy(bytes, base, length); put32(bytes + 32, totals[i]); rejected_file(name, bytes, length);
    }
    memcpy(bytes, base, length); bytes[56] = '/';
    put32(bytes + length - 4, reference_crc(bytes + 32, length - 36)); rejected_file(name, bytes, length);
    memcpy(bytes, base, length); bytes[length - 1] ^= 0x80; rejected_file(name, bytes, length);
    size_t next = frame(base, length, "key", "x", 1, 1, 1); rejected_file(name, base, next);
    next = frame(base, length, "key", "x", 1, 1, UINT64_MAX); rejected_file(name, base, next);
    next = frame(base, length, "missing", NULL, 0, 2, 2); rejected_file(name, base, next);
    next = frame(base, length, "key", "x", 1, 2, 2); rejected_file(name, base, next);
}

static void full_replay_before_mutation_and_external_change(void)
{
    char name[DB_MAX_PATH + 1]; path(name); Db db = {0}; fault_reset();
    CHECK(db_create(&db, name) == DB_OK && db_put(&db, "key", "old", 3) == DB_OK);
    CHECK(db_put(&db, "key", "new", 3) == DB_OK);
    size_t length; unsigned char *bytes = file_bytes(name, &length);
    bytes[32 + 24 + 3] ^= 1; write_fixture(name, bytes, length);
    CHECK(db_put(&db, "added", "x", 1) == DB_CORRUPT); poisoned(&db);
    file_is(name, bytes, length); close_db(&db); free(bytes);
    path(name); CHECK(db_create(&db, name) == DB_OK && db_put(&db, "key", "old", 3) == DB_OK);
    bytes = file_bytes(name, &length); unsigned char changed[512]; memcpy(changed, bytes, length); free(bytes);
    size_t extra = frame(changed, length, "external", "x", 1, 1, 2); write_fixture(name, changed, extra);
    CHECK(db_delete(&db, "key") == DB_CHANGED); poisoned(&db); file_is(name, changed, extra); close_db(&db);
    CHECK(db_open(&db, name) == DB_OK); value_is(&db, "external", "x", 1); close_db(&db);
    /* Same length, valid changed CRC catches changes that size/count alone miss. */
    CHECK(db_open(&db, name) == DB_OK); changed[32 + 24 + 3] ^= 1;
    put32(changed + length - 4, reference_crc(changed + 32, length - 36)); write_fixture(name, changed, extra);
    CHECK(db_put(&db, "key", "next", 4) == DB_CHANGED); poisoned(&db); close_db(&db);
}

static void exact_live_history_and_file_quotas(void)
{
    unsigned char *bytes = malloc((size_t)DB_MAX_FILE + 1); CHECK(bytes != NULL);
    unsigned char value[DB_MAX_VALUE]; memset(value, 0x49, sizeof(value));
    char name[DB_MAX_PATH + 1]; path(name); size_t length = header(bytes);
    for (size_t i = 0; i < DB_MAX_ENTRIES; ++i) {
        char key[16]; (void)snprintf(key, sizeof(key), "k%03zu", i);
        length = frame(bytes, length, key, NULL, 0, 1, i + 1);
    }
    write_fixture(name, bytes, length); Db db = {0}; fault_reset(); CHECK(db_open(&db, name) == DB_OK);
    CHECK(db_put(&db, "overflow", "x", 1) == DB_LIMIT); file_is(name, bytes, length);
    CHECK(db_put(&db, "k000", value, sizeof(value)) == DB_OK);
    CHECK(db_delete(&db, "k001") == DB_OK && db_put(&db, "replacement", NULL, 0) == DB_OK);
    CHECK(stats_of(&db).live_entries == DB_MAX_ENTRIES); close_db(&db);
    length = header(bytes);
    for (size_t i = 0; i < DB_MAX_RECORDS; ++i) length = frame(bytes, length, "k", NULL, 0, 1, i + 1);
    write_fixture(name, bytes, length); CHECK(db_open(&db, name) == DB_OK);
    CHECK(stats_of(&db).history_records == DB_MAX_RECORDS);
    CHECK(db_put(&db, "k", NULL, 0) == DB_LIMIT && db_delete(&db, "k") == DB_LIMIT);
    file_is(name, bytes, length); value_is(&db, "k", NULL, 0); close_db(&db);
    length = frame(bytes, length, "k", NULL, 0, 1, DB_MAX_RECORDS + 1); rejected_file(name, bytes, length);
    length = header(bytes); size_t records = 0;
    while (length < DB_MAX_FILE) {
        size_t remaining = DB_MAX_FILE - length; CHECK(remaining >= 29);
        size_t payload = remaining - 29; if (payload > DB_MAX_VALUE) payload = DB_MAX_VALUE;
        length = frame(bytes, length, "k", value, payload, 1, ++records);
    }
    CHECK(records <= DB_MAX_RECORDS && length == DB_MAX_FILE);
    write_fixture(name, bytes, length); CHECK(db_open(&db, name) == DB_OK);
    CHECK(db_put(&db, "k", NULL, 0) == DB_LIMIT && db_delete(&db, "k") == DB_LIMIT);
    file_is(name, bytes, length); close_db(&db);
    bytes[length] = 0; rejected_file(name, bytes, length + 1); free(bytes);
}

static void short_io_eintr_and_no_append_allocations(void)
{
    char name[DB_MAX_PATH + 1]; path(name); Db db = {0}; fault_reset();
    fault_io_caps(3, 5); fault_fail(FAULT_WRITE, 1, EINTR);
    CHECK(db_create(&db, name) == DB_OK);
    fault_reset(); fault_io_caps(3, 5); fault_fail(FAULT_READ, 1, EINTR); fault_fail(FAULT_WRITE, 1, EINTR);
    fault_always(FAULT_ALLOC, ENOMEM);
    CHECK(db_put(&db, "key", "synthetic", 9) == DB_OK);
    CHECK(fault_stats().calls[FAULT_ALLOC] == 0 && fault_stats().calls[FAULT_WRITE] > 1);
    value_is(&db, "key", "synthetic", 9); CHECK(db_delete(&db, "key") == DB_OK);
    CHECK(fault_stats().calls[FAULT_ALLOC] == 0); close_db(&db);
    fault_reset(); fault_io_caps(2, 0); fault_fail(FAULT_READ, 1, EINTR);
    CHECK(db_open(&db, name) == DB_OK); CHECK(stats_of(&db).history_records == 2); close_db(&db);
}

static void uncertain_writes_poison_and_partial_tail_rejects(void)
{
    for (size_t mode = 0; mode < 4; ++mode) {
        char name[DB_MAX_PATH + 1]; path(name); Db db = {0}; fault_reset(); CHECK(db_create(&db, name) == DB_OK);
        fault_reset();
        if (mode == 0) fault_fail(FAULT_WRITE, 1, EIO);
        if (mode == 1) { fault_io_caps(0, 7); fault_fail(FAULT_WRITE, 2, EIO); }
        if (mode == 2) fault_fail(FAULT_WRITE, 1, 0);
        if (mode == 3) fault_always(FAULT_WRITE, EINTR);
        CHECK(db_put(&db, "key", "value", 5) == DB_UNCERTAIN); poisoned(&db);
        CHECK(fault_stats().calls[FAULT_WRITE] <= 33);
        close_db(&db); fault_reset();
        if (mode == 1) {
            size_t length; unsigned char *bytes = file_bytes(name, &length); CHECK(length == 39);
            CHECK(db_open(&db, name) == DB_CORRUPT && db.impl == NULL); file_is(name, bytes, length); free(bytes); clean_resources();
        } else { CHECK(db_open(&db, name) == DB_OK); CHECK(stats_of(&db).history_records == 0); close_db(&db); }
    }
}

static void uncertain_fsync_and_initialization_boundaries(void)
{
    for (size_t which = 1; which <= 2; ++which) {
        char name[DB_MAX_PATH + 1]; path(name); Db db = {0}; fault_reset(); fault_fail(FAULT_SYNC, which, EIO);
        CHECK(db_create(&db, name) == DB_UNCERTAIN && db.impl == NULL); clean_resources();
        size_t length; unsigned char *bytes = file_bytes(name, &length); CHECK(length == DB_HEADER_SIZE); free(bytes);
        fault_reset(); CHECK(db_open(&db, name) == DB_OK); close_db(&db);
    }
    for (size_t mode = 0; mode < 2; ++mode) {
        char name[DB_MAX_PATH + 1]; path(name); Db db = {0}; fault_reset(); CHECK(db_create(&db, name) == DB_OK);
        fault_reset(); fault_fail(FAULT_SYNC, 1, mode == 0 ? EIO : EINTR);
        CHECK(db_put(&db, "key", "written", 7) == DB_UNCERTAIN); CHECK(fault_stats().calls[FAULT_SYNC] == 1);
        poisoned(&db); close_db(&db); fault_reset();
        CHECK(db_open(&db, name) == DB_OK); value_is(&db, "key", "written", 7); close_db(&db);
    }
    char partial[DB_MAX_PATH + 1]; path(partial); Db db = {0}; fault_reset(); fault_io_caps(0, 7); fault_fail(FAULT_WRITE, 2, EIO);
    CHECK(db_create(&db, partial) == DB_UNCERTAIN && db.impl == NULL); clean_resources();
    size_t length; unsigned char *bytes = file_bytes(partial, &length); CHECK(length == 7); free(bytes);
    fault_reset(); CHECK(db_open(&db, partial) == DB_CORRUPT); clean_resources();
}

static void allocation_open_read_lock_and_close_failures(void)
{
    char name[DB_MAX_PATH + 1]; path(name); Db db = {0}; fault_reset(); fault_fail(FAULT_ALLOC, 1, ENOMEM);
    CHECK(db_create(&db, name) == DB_NO_MEMORY && db.impl == NULL); CHECK(access(name, F_OK) == -1 && errno == ENOENT);
    clean_resources(); fault_reset(); CHECK(db_create(&db, name) == DB_OK);
    CHECK(db_put(&db, "key", "value", 5) == DB_OK); close_db(&db);
    size_t length; unsigned char *bytes = file_bytes(name, &length);
    fault_reset(); fault_fail(FAULT_ALLOC, 1, ENOMEM); CHECK(db_open(&db, name) == DB_NO_MEMORY && db.impl == NULL);
    clean_resources(); file_is(name, bytes, length);
    fault_reset(); CHECK(db_open(&db, name) == DB_OK); size_t opens = fault_stats().calls[FAULT_OPEN];
    size_t path_closes = fault_stats().calls[FAULT_CLOSE]; close_db(&db);
    for (size_t fail = 1; fail <= opens; ++fail) {
        fault_reset(); fault_fail(FAULT_OPEN, fail, EACCES);
        CHECK(db_open(&db, name) == DB_IO && db.impl == NULL); clean_resources(); file_is(name, bytes, length);
    }
    for (size_t fail = 1; fail <= path_closes; ++fail) {
        fault_reset(); fault_fail(FAULT_CLOSE, fail, EIO);
        CHECK(db_open(&db, name) == DB_IO && db.impl == NULL); clean_resources(); file_is(name, bytes, length);
    }
    fault_reset(); fault_fail(FAULT_LOCK, 1, EWOULDBLOCK);
    CHECK(db_open(&db, name) == DB_BUSY && db.impl == NULL); clean_resources();
    fault_reset(); fault_fail(FAULT_LOCK, 1, EIO);
    CHECK(db_open(&db, name) == DB_IO && db.impl == NULL); clean_resources();
    fault_reset(); fault_fail(FAULT_READ, 1, EIO);
    CHECK(db_open(&db, name) == DB_IO && db.impl == NULL); clean_resources();
    fault_reset(); fault_fail(FAULT_READ, 1, 0);
    CHECK(db_open(&db, name) == DB_CORRUPT && db.impl == NULL); clean_resources();
    fault_reset(); fault_always(FAULT_READ, EINTR);
    CHECK(db_open(&db, name) == DB_IO && db.impl == NULL); CHECK(fault_stats().calls[FAULT_READ] <= 33); clean_resources();
    fault_reset(); CHECK(db_open(&db, name) == DB_OK); fault_reset(); fault_io_caps(7, 0); fault_fail(FAULT_READ, 2, EIO);
    unsigned char output[16], saved_output[16]; memset(output, 0xa5, sizeof(output)); memcpy(saved_output, output, sizeof(output)); size_t count = 99;
    CHECK(db_get(&db, "key", output, sizeof(output), &count) == DB_IO && count == 99); poisoned(&db); close_db(&db);
    CHECK(memcmp(output, saved_output, sizeof(output)) == 0);
    fault_reset(); CHECK(db_open(&db, name) == DB_OK); fault_reset(); fault_fail(FAULT_READ, 1, EIO);
    CHECK(db_put(&db, "key", "new", 3) == DB_IO); poisoned(&db); file_is(name, bytes, length); close_db(&db);
    fault_reset(); CHECK(db_open(&db, name) == DB_OK); fault_reset(); fault_fail(FAULT_CLOSE, 1, EINTR);
    CHECK(db_close(&db) == DB_IO && db.impl == NULL && fault_stats().calls[FAULT_CLOSE] == 1); clean_resources();
    CHECK(db_close(&db) == DB_OK); free(bytes);
}

static void path_constraints_and_lifetime_lock(void)
{
    char name[DB_MAX_PATH + 1], other[DB_MAX_PATH + 1]; path(name); path(other);
    Db db = {0}, second = {0}; fault_reset(); CHECK(db_create(&db, name) == DB_OK);
    CHECK(db_open(&second, name) == DB_BUSY && second.impl == NULL); close_db(&db);
    CHECK(db_open(&second, name) == DB_OK); close_db(&second);
    CHECK(symlink(name, other) == 0); CHECK(db_open(&db, other) == DB_INVALID); CHECK(unlink(other) == 0); clean_resources();
    CHECK(link(name, other) == 0); CHECK(db_open(&db, name) == DB_INVALID); CHECK(unlink(other) == 0); clean_resources();
    CHECK(mkfifo(other, 0600) == 0); CHECK(db_open(&db, other) == DB_INVALID); CHECK(unlink(other) == 0); clean_resources();
    CHECK(mkdir(other, 0700) == 0); CHECK(db_open(&db, other) != DB_OK); CHECK(rmdir(other) == 0); clean_resources();
    char directory[DB_MAX_PATH + 1], alias[DB_MAX_PATH + 1], nested[DB_MAX_PATH + 1]; path(directory); path(alias);
    CHECK(mkdir(directory, 0700) == 0 && symlink(directory, alias) == 0);
    int used = snprintf(nested, sizeof(nested), "%s/new.db", alias); CHECK(used > 0 && (size_t)used < sizeof(nested));
    CHECK(db_create(&db, nested) == DB_INVALID && db.impl == NULL); clean_resources();
    CHECK(unlink(alias) == 0 && rmdir(directory) == 0);
    const char *bad[] = {"", "/", ".", "..", "a//b", "a/../b", "a/./b", "a/"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) CHECK(db_open(&db, bad[i]) == DB_INVALID);
    clean_resources();
}

typedef struct { int live; unsigned char value[32]; size_t length; uint64_t sequence; } Model;
static void seeded_reference_model_and_restarts(void)
{
    Model model[24] = {{0}}; char name[DB_MAX_PATH + 1]; path(name); Db db = {0}; fault_reset(); CHECK(db_create(&db, name) == DB_OK);
    uint32_t random = UINT32_C(0x50c0ffee); size_t puts = 0, deletes = 0, bytes = 32;
    for (size_t step = 0; step < 300; ++step) {
        random = random * UINT32_C(1664525) + UINT32_C(1013904223); size_t slot = (random >> 8) % 24;
        char key[8]; (void)snprintf(key, sizeof(key), "m%02zu", slot);
        unsigned action = random % 3;
        if (action == 0) {
            unsigned char value[32]; size_t length = (random >> 16) % 32;
            for (size_t i = 0; i < length; ++i) { random = random * UINT32_C(1664525) + UINT32_C(1013904223); value[i] = (unsigned char)(random >> 24); }
            CHECK(db_put(&db, key, value, length) == DB_OK); ++puts; bytes += 31 + length;
            model[slot].live = 1; model[slot].length = length; model[slot].sequence = puts + deletes;
            memcpy(model[slot].value, value, length);
        } else if (action == 1) {
            CHECK(db_delete(&db, key) == (model[slot].live ? DB_OK : DB_NOT_FOUND));
            if (model[slot].live) { ++deletes; bytes += 31; model[slot].live = 0; }
        } else if (model[slot].live) value_is(&db, key, model[slot].value, model[slot].length);
        if (step % 23 == 0) { close_db(&db); CHECK(db_open(&db, name) == DB_OK); }
        DbItem items[24]; size_t count = 99; CHECK(db_list(&db, items, 24, &count) == DB_OK);
        size_t live = 0, live_bytes = 0;
        for (size_t i = 0; i < 24; ++i) {
            (void)snprintf(key, sizeof(key), "m%02zu", i);
            if (model[i].live) {
                CHECK(live < count && strcmp(items[live].key, key) == 0);
                CHECK(items[live].sequence == model[i].sequence && items[live].value_length == model[i].length);
                value_is(&db, key, model[i].value, model[i].length); ++live; live_bytes += model[i].length;
            } else {
                unsigned char value[32]; size_t length = 99;
                CHECK(db_get(&db, key, value, sizeof(value), &length) == DB_NOT_FOUND && length == 99);
            }
        }
        DbStats stats = stats_of(&db);
        CHECK(count == live && stats.live_entries == live && stats.live_key_bytes == live * 3 && stats.live_value_bytes == live_bytes);
        CHECK(stats.put_records == puts && stats.delete_records == deletes && stats.history_records == puts + deletes);
        CHECK(stats.next_sequence == puts + deletes + 1 && stats.file_bytes == bytes);
    }
    close_db(&db);
}

static void run(const char *name, void (*test)(void))
{ test(); ++cases; printf("ok %zu - %s\n", cases, name); }
int main(void)
{
    char temporary[] = "/tmp/p100-db-tests-XXXXXX";
    CHECK(mkdtemp(temporary) != NULL && realpath(temporary, scratch) != NULL);
    CHECK(atexit(cleanup) == 0);
    run("known CRC and independently encoded binary replay", known_crc_and_independent_replay);
    run("binary CRUD, output buffers and exclusive initialization", binary_crud_buffers_and_exclusive_create);
    run("arguments and exact key/value bounds", argument_and_key_value_boundaries);
    run("every prefix and corrupt superseded history", every_prefix_and_corrupt_superseded_history);
    run("malformed headers, frames and sequence order", malformed_headers_frames_and_sequences);
    run("full replay before mutation and external history changes", full_replay_before_mutation_and_external_change);
    run("exact live, history and file quotas", exact_live_history_and_file_quotas);
    run("short IO, EINTR and no allocation during append", short_io_eintr_and_no_append_allocations);
    run("uncertain writes poison and partial tails stay untouched", uncertain_writes_poison_and_partial_tail_rejects);
    run("file/parent fsync boundaries and uncertain complete records", uncertain_fsync_and_initialization_boundaries);
    run("allocation, open, read, lock and close failures", allocation_open_read_lock_and_close_failures);
    run("path safety, single links and lifetime locking", path_constraints_and_lifetime_lock);
    run("300 seeded reference-model operations and restarts", seeded_reference_model_and_restarts);
    printf("unit cases: %zu; seeded model operations: 300; assertions: %zu passed\n", cases, checks);
    return 0;
}
