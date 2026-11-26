/* File kinds (fileicons.c): the mark a file gets and its color, dark and
 * light; the tables are generated from Winc (filekinds_table.c). */
#ifndef YC_FILEKINDS_H
#define YC_FILEKINDS_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    G_PLAIN, G_CODE, G_TEXT, G_DATA, G_SHELL, G_IMAGE, G_ARCHIVE, G_AUDIO, G_VIDEO, G_FONT, G_BINARY, G_LOCK, G_JSON,
    G_CONFIG, G_MARKDOWN, G_DOCKER, G_GIT, G_LICENSE, G_INFO, G_KEY, G_PACKAGE, G_TABLE, G_DATABASE, G_LETTERS, G_JAVA,
    G_PROJECT
} yc_glyph;

typedef struct { yc_glyph g; const char *letters; uint32_t color[2]; } yc_file_kind;
typedef struct { const char *key; yc_file_kind k; } yc_file_kind_row;

extern const yc_file_kind_row yc_file_kinds_by_name[];
extern const int yc_file_kinds_by_name_count;
extern const yc_file_kind_row yc_file_kinds_by_ext[];
extern const int yc_file_kinds_by_ext_count;

yc_file_kind yc_file_kind_of(const char *name);   /* fileicons.c: Winc's file_kind */

#endif
