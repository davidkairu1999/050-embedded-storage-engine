#include "db.h"
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>

static const char *name(DbStatus status)
{
    switch (status) {
    case DB_OK: return "OK";
    case DB_INVALID: return "INVALID";
    case DB_NOT_FOUND: return "NOT_FOUND";
    case DB_EXISTS: return "EXISTS";
    case DB_LIMIT: return "LIMIT";
    case DB_BUFFER: return "BUFFER";
    case DB_BUSY: return "BUSY";
    case DB_IO: return "IO";
    case DB_CORRUPT: return "CORRUPT";
    case DB_CHANGED: return "CHANGED";
    case DB_UNCERTAIN: return "UNCERTAIN";
    case DB_POISONED: return "POISONED";
    case DB_NO_MEMORY: return "NO_MEMORY";
    }
    return "INVALID";
}
static int report(DbStatus status)
{
    fprintf(stderr, "ERROR\t%s\n", name(status));
    if (status == DB_UNCERTAIN)
        fputs("Persistence outcome uncertain; file evidence preserved. Close/reopen for complete validation.\n", stderr);
    return status == DB_NOT_FOUND ? 3 : (status == DB_INVALID || status == DB_BUFFER) ? 2 : 1;
}
static int value_length(const char *text, size_t *length)
{
    size_t n = 0;
    while (text[n] != '\0') {
        unsigned char c = (unsigned char)text[n++];
        if (n > DB_MAX_VALUE || c < 32 || c > 126) return 0;
    }
    *length = n;
    return 1;
}
static int output_result(void)
{
    int output_error = ferror(stdout);
    if (fflush(stdout) != 0 || output_error) {
        fputs("ERROR\tOUTPUT\nOutput failed; any previously synchronized mutation remains committed.\n", stderr);
        return 1;
    }
    return 0;
}
int main(int argc, char **argv)
{
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) return report(DB_IO);
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        (void)puts("usage: storage-engine INIT PATH | PUT PATH KEY VALUE | GET PATH KEY\n"
                    "       storage-engine DELETE PATH KEY | LIST PATH | STATS PATH\n"
                    "Only explicitly selected owned synthetic database files. No repair or compaction.");
        return output_result();
    }
    int init = argc == 3 && strcmp(argv[1], "INIT") == 0;
    int put = argc == 5 && strcmp(argv[1], "PUT") == 0;
    int get = argc == 4 && strcmp(argv[1], "GET") == 0;
    int deleting = argc == 4 && strcmp(argv[1], "DELETE") == 0;
    int list = argc == 3 && strcmp(argv[1], "LIST") == 0;
    int stats = argc == 3 && strcmp(argv[1], "STATS") == 0;
    if (!(init || put || get || deleting || list || stats)) return report(DB_INVALID);
    size_t length = 0;
    if (put && !value_length(argv[4], &length)) return report(DB_INVALID);
    Db db = {0};
    DbStatus status = init ? db_create(&db, argv[2]) : db_open(&db, argv[2]);
    if (status != DB_OK) return report(status);
    unsigned char value[DB_MAX_VALUE];
    DbItem items[DB_MAX_ENTRIES];
    DbStats metadata = {0};
    size_t count = 0;
    if (put) status = db_put(&db, argv[3], argv[4], length);
    else if (get) status = db_get(&db, argv[3], value, sizeof(value), &length);
    else if (deleting) status = db_delete(&db, argv[3]);
    else if (list) status = db_list(&db, items, DB_MAX_ENTRIES, &count);
    else if (stats) status = db_stats(&db, &metadata);
    DbStatus closed = db_close(&db);
    if (status == DB_OK) status = closed;
    if (status != DB_OK) return report(status);
    if (init || put || deleting) printf("OK\t%s\n", argv[1]);
    else if (get) {
        printf("VALUE\t%s\tlength=%zu\thex=", argv[3], length);
        for (size_t i = 0; i < length; ++i) printf("%02x", value[i]);
        putchar('\n');
    } else if (list) {
        for (size_t i = 0; i < count; ++i)
            printf("KEY\t%s\tlength=%zu\tsequence=%" PRIu64 "\n",
                   items[i].key, items[i].value_length, items[i].sequence);
    } else {
        printf("STATS\tlive_entries=%zu\thistory_records=%zu\tput_records=%zu\tdelete_records=%zu"
               "\tlive_key_bytes=%zu\tlive_value_bytes=%zu\tfile_bytes=%zu\tnext_sequence=%" PRIu64 "\n",
               metadata.live_entries, metadata.history_records, metadata.put_records, metadata.delete_records,
               metadata.live_key_bytes, metadata.live_value_bytes, metadata.file_bytes, metadata.next_sequence);
    }
    return output_result();
}
