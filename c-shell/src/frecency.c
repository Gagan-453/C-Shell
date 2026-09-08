#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <limits.h>
#include "frecency.h"

typedef struct {
    char path[PATH_MAX];
    int freq;
    long last_visit;
} FrecencyEntry;

static void get_db_path(char *db_path) {
    char *home = getenv("HOME");
    if (home) {
        snprintf(db_path, PATH_MAX, "%s/.hop_db", home);
    } else {
        strcpy(db_path, ".hop_db"); // file to store entries in
    }
}

void update_frecency(const char *path) {
    char db_path[PATH_MAX];
    get_db_path(db_path);

    FrecencyEntry entries[1024];
    int count = 0;

    FILE *f = fopen(db_path, "r");

    //read file into entries
    if (f) {
        while (fscanf(f, "%4095s %d %ld", entries[count].path, &entries[count].freq, &entries[count].last_visit) == 3) {
            count++;
            if (count >= 1024) break;
        }
        fclose(f);
    }

    //if entry already exists, update freq
    int found = 0;
    for (int i = 0; i < count; i++) {
        if (strcmp(entries[i].path, path) == 0) {
            entries[i].freq++;
            entries[i].last_visit = time(NULL);
            found = 1;
            break;
        }
    }

    if (!found && count < 1024) {
        strcpy(entries[count].path, path);
        entries[count].freq = 1;
        entries[count].last_visit = time(NULL);
        count++;
    }

    f = fopen(db_path, "w");
    if (f) {
        for (int i = 0; i < count; i++) {
            fprintf(f, "%s %d %ld\n", entries[i].path, entries[i].freq, entries[i].last_visit);
        }
        fclose(f);
    }
}

char* find_frecency_match(const char *name) {
    char db_path[PATH_MAX];
    get_db_path(db_path);

    FrecencyEntry entries[1024];
    int count = 0;

    FILE *f = fopen(db_path, "r");
    if (!f) return NULL;

    while (fscanf(f, "%4095s %d %ld", entries[count].path, &entries[count].freq, &entries[count].last_visit) == 3) {
        count++;
        if (count >= 1024) break;
    }
    fclose(f);

    FrecencyEntry *best_match = NULL;

    for (int i = 0; i < count; i++) {
        //if name is substring of the entries, return the best_match (with high freq or if freq equal, most recently visited) among them
        if (strstr(entries[i].path, name) != NULL) {
            if (access(entries[i].path, F_OK) == 0) {
                if (best_match == NULL) {
                    best_match = &entries[i];
                } else {
                    if (entries[i].freq > best_match->freq || 
                       (entries[i].freq == best_match->freq && entries[i].last_visit > best_match->last_visit)) {
                        best_match = &entries[i];
                    }
                }
            }
        }
    }

    if (best_match) {
        static char result[PATH_MAX];
        strcpy(result, best_match->path);
        return result;
    }

    return NULL;
}