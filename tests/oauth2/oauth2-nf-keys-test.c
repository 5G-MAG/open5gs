/*
 * The "<nf>.oauth2" section is read by the sbi library (ogs_sbi_oauth2_parse_config()), not by the configuration parser of the NF.
 * Each NF parser that leaves the sections of the sbi library to it ("handle config in sbi library") has to name "oauth2" among
 * them, or the NF warns "unknown key `oauth2`" at start when the section is set.
 *
 * The parsers cannot be run side by side in one process (each NF has its own context and main), so this test reads the sources:
 * it takes every src/<nf>/context.c that has such a list and requires the "oauth2" entry in it. A new NF that has the list but
 * not the entry fails here. Argument: the src directory.
 */

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int checks, failures, with_list;

static char *read_file(const char *path)
{
    FILE *fp = fopen(path, "rb");
    long size;
    char *text;

    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    size = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    text = malloc((size_t)size + 1);
    if (text && fread(text, 1, (size_t)size, fp) != (size_t)size) {
        free(text);
        text = NULL;
    }
    if (text) text[size] = '\0';
    fclose(fp);
    return text;
}

int main(int argc, char *argv[])
{
    DIR *dir;
    struct dirent *entry;

    if (argc != 2) {
        fprintf(stderr, "usage: %s <src directory>\n", argv[0]);
        return 2;
    }
    dir = opendir(argv[1]);
    if (!dir) {
        fprintf(stderr, "cannot open %s\n", argv[1]);
        return 2;
    }
    while ((entry = readdir(dir)) != NULL) {
        char path[1024];
        char *text;

        if (entry->d_name[0] == '.') continue;
        snprintf(path, sizeof(path), "%s/%s/context.c", argv[1], entry->d_name);
        text = read_file(path);
        if (!text) continue;
        if (strstr(text, "handle config in sbi library")) {
            with_list++;
            checks++;
            if (!strstr(text, "\"oauth2\"")) {
                failures++;
                fprintf(stderr, "FAIL %s: no \"oauth2\" among the keys left to the sbi library\n", path);
            }
        }
        free(text);
    }
    closedir(dir);
    /* the scan found the parsers at all (the NFs that have the sbi section) */
    checks++;
    if (with_list < 10) {
        failures++;
        fprintf(stderr, "FAIL only %d parsers found under %s\n", with_list, argv[1]);
    }
    fprintf(stderr, "%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
