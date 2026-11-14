/* mkscene: write a made-up night to a new store file, for running the analysis
 * with no hardware. Every record is marked SYNTHETIC; this is never evidence.
 *
 *   mkscene list              the scenes and what each shows
 *   mkscene <scene> <file>    write one; refuses an existing file */
#include "scenes.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "list") == 0) {
        for (int i = 0; i < scene_count(); i++)
            printf("%-14s %s\n", scene_name(i), scene_about(i));
        return 0;
    }
    if (argc != 3) {
        fprintf(stderr, "usage: mkscene list | mkscene <scene> <file>\n");
        return 1;
    }
    long n = scene_write(argv[1], argv[2]);
    if (n < 0) {
        if (errno == ENOENT)
            fprintf(stderr, "mkscene: no scene named %s (try: mkscene list)\n", argv[1]);
        else
            fprintf(stderr, "mkscene: %s: %s\n", argv[2], strerror(errno));
        return 1;
    }
    printf("wrote %ld SYNTHETIC records (scene %s) to %s\n", n, argv[1], argv[2]);
    return 0;
}
