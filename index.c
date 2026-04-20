// index.c — Staging area implementation
//
// Text format of .pes/index (one entry per line, sorted by path):
//
// <mode-octal> <64-char-hex-hash> <mtime-seconds> <size> <path>
//
// Example:
// 100644 a1b2c3d4e5f6... 1699900000 42 README.md
// 100644 f7e8d9c0b1a2... 1699900100 128 src/main.c
//
// PROVIDED functions: index_find, index_remove, index_status
// TODO functions: index_load, index_save, index_add

#include "index.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>

// Forward declaration (implemented in object.c)
int object_write(ObjectType type, const void *data, size_t len, ObjectID *id_out);

// ─── PROVIDED ────────────────────────────────────────────────────────────────

IndexEntry* index_find(Index *index, const char *path) {
    for (int i = 0; i < index->count; i++) {
        if (strcmp(index->entries[i].path, path) == 0)
            return &index->entries[i];
    }
    return NULL;
}

int index_remove(Index *index, const char *path) {
    for (int i = 0; i < index->count; i++) {
        if (strcmp(index->entries[i].path, path) == 0) {
            int remaining = index->count - i - 1;
            if (remaining > 0)
                memmove(&index->entries[i], &index->entries[i + 1],
                        remaining * sizeof(IndexEntry));
            index->count--;
            return index_save(index);
        }
    }
    fprintf(stderr, "error: '%s' is not in the index\n", path);
    return -1;
}

int index_status(const Index *index) {
    printf("Staged changes:\n");
    int staged_count = 0;
    for (int i = 0; i < index->count; i++) {
        printf("    staged: %s\n", index->entries[i].path);
        staged_count++;
    }
    if (staged_count == 0) printf("    (nothing to show)\n");
    printf("\n");

    printf("Unstaged changes:\n");
    int unstaged_count = 0;
    for (int i = 0; i < index->count; i++) {
        struct stat st;
        if (stat(index->entries[i].path, &st) != 0) {
            printf("    deleted: %s\n", index->entries[i].path);
            unstaged_count++;
        } else {
            if (st.st_mtime != (time_t)index->entries[i].mtime_sec ||
                (uint32_t)st.st_size != index->entries[i].size) {
                printf("    modified: %s\n", index->entries[i].path);
                unstaged_count++;
            }
        }
    }
    if (unstaged_count == 0) printf("    (nothing to show)\n");
    printf("\n");

    printf("Untracked files:\n");
    int untracked_count = 0;
    DIR *dir = opendir(".");
    if (dir) {
        struct dirent *ent;
        while ((ent = readdir(dir)) != NULL) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
            if (strcmp(ent->d_name, ".pes") == 0) continue;
            if (strcmp(ent->d_name, "pes") == 0) continue;
            if (strstr(ent->d_name, ".o") != NULL) continue;

            int is_tracked = 0;
            for (int i = 0; i < index->count; i++) {
                if (strcmp(index->entries[i].path, ent->d_name) == 0) {
                    is_tracked = 1;
                    break;
                }
            }
            if (!is_tracked) {
                struct stat st;
                stat(ent->d_name, &st);
                if (S_ISREG(st.st_mode)) {
                    printf("    untracked: %s\n", ent->d_name);
                    untracked_count++;
                }
            }
        }
        closedir(dir);
    }
    if (untracked_count == 0) printf("    (nothing to show)\n");
    printf("\n");
    return 0;
}

// ─── IMPLEMENTED ─────────────────────────────────────────────────────────────

// Load the index from .pes/index.
// Returns 0 on success (including when file doesn't exist yet).
int index_load(Index *index) {
    index->count = 0;

    FILE *f = fopen(INDEX_FILE, "r");
    if (!f) {
        // File doesn't exist yet — empty index is valid, not an error
        return 0;
    }

    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (line[0] == '\0') continue;
        if (index->count >= MAX_INDEX_ENTRIES) break;

        IndexEntry *entry = &index->entries[index->count];

        char hex[HASH_HEX_SIZE + 1];
        unsigned long long mtime;
        unsigned int size;
        unsigned int mode;
        char path[512];

        if (sscanf(line, "%o %64s %llu %u %511s",
                   &mode, hex, &mtime, &size, path) != 5) {
            continue;
        }

        if (hex_to_hash(hex, &entry->hash) != 0) continue;

        entry->mode      = (uint32_t)mode;
        entry->mtime_sec = (uint64_t)mtime;
        entry->size      = (uint32_t)size;
        strncpy(entry->path, path, sizeof(entry->path) - 1);
        entry->path[sizeof(entry->path) - 1] = '\0';

        index->count++;
    }

    fclose(f);
    return 0;
}

// Comparator for qsort by path
static int compare_by_path(const void *a, const void *b) {
    return strcmp(((const IndexEntry *)a)->path, ((const IndexEntry *)b)->path);
}

// Save the index to .pes/index atomically.
// Returns 0 on success, -1 on error.
int index_save(const Index *index) {
    // Heap-allocate the sorted copy — Index is ~5.5MB, too big for the stack
    Index *sorted = malloc(sizeof(Index));
    if (!sorted) return -1;
    memcpy(sorted, index, sizeof(Index));
    qsort(sorted->entries, (size_t)sorted->count, sizeof(IndexEntry), compare_by_path);

    char tmp_path[256];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", INDEX_FILE);

    FILE *f = fopen(tmp_path, "w");
    if (!f) { free(sorted); return -1; }

    for (int i = 0; i < sorted->count; i++) {
        const IndexEntry *entry = &sorted->entries[i];
        char hex[HASH_HEX_SIZE + 1];
        hash_to_hex(&entry->hash, hex);
        fprintf(f, "%o %s %llu %u %s\n",
                (unsigned int)entry->mode,
                hex,
                (unsigned long long)entry->mtime_sec,
                (unsigned int)entry->size,
                entry->path);
    }

    fflush(f);
    fsync(fileno(f));
    fclose(f);
    free(sorted);

    if (rename(tmp_path, INDEX_FILE) != 0) {
        unlink(tmp_path);
        return -1;
    }

    return 0;
}

// Stage a file for the next commit.
// Returns 0 on success, -1 on error.
int index_add(Index *index, const char *path) {
    // Step 1: Read the file contents
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "error: cannot open '%s'\n", path);
        return -1;
    }

    fseek(f, 0, SEEK_END);
    long file_size = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (file_size < 0) { fclose(f); return -1; }

    // +1 so malloc(0) is never called on empty files
    uint8_t *contents = malloc((size_t)file_size + 1);
    if (!contents) { fclose(f); return -1; }

    size_t n_read = fread(contents, 1, (size_t)file_size, f);
    fclose(f);

    // Step 2: Write blob to object store
    ObjectID blob_id;
    if (object_write(OBJ_BLOB, contents, n_read, &blob_id) != 0) {
        free(contents);
        fprintf(stderr, "error: failed to write blob for '%s'\n", path);
        return -1;
    }
    free(contents);

    // Step 3: Get file metadata
    struct stat st;
    if (lstat(path, &st) != 0) return -1;

    uint32_t mode;
    if (S_ISDIR(st.st_mode))       mode = 0040000;
    else if (st.st_mode & S_IXUSR) mode = 0100755;
    else                            mode = 0100644;

    // Step 4: Update or insert index entry
    IndexEntry *existing = index_find(index, path);
    if (existing) {
        memcpy(existing->hash.hash, blob_id.hash, HASH_SIZE);
        existing->mtime_sec = (uint64_t)st.st_mtime;
        existing->size      = (uint32_t)st.st_size;
        existing->mode      = mode;
    } else {
        if (index->count >= MAX_INDEX_ENTRIES) {
            fprintf(stderr, "error: index is full\n");
            return -1;
        }
        IndexEntry *entry = &index->entries[index->count++];
        strncpy(entry->path, path, sizeof(entry->path) - 1);
        entry->path[sizeof(entry->path) - 1] = '\0';
        memcpy(entry->hash.hash, blob_id.hash, HASH_SIZE);
        entry->mtime_sec = (uint64_t)st.st_mtime;
        entry->size      = (uint32_t)st.st_size;
        entry->mode      = mode;
    }

    // Step 5: Save the updated index
    return index_save(index);
}
