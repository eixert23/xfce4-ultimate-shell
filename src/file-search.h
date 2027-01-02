#ifndef FILE_SEARCH_H
#define FILE_SEARCH_H
#include <gtk/gtk.h>

/* Files and folders in the home folder, by name. The names are read in the background when a
   search starts, stay in memory for a few minutes, and are never written anywhere. */
typedef struct {
    gchar    *path;
    gboolean  dir;
    gint      rank;                          /* 0: starts with it, 1: a word does, 2: somewhere */
} FileHit;

void       file_search_begin(void);          /* a search box came up: read the names, unless they are fresh */
GPtrArray *file_search_find(const gchar *text, gint max);   /* of FileHit, best first. Never NULL */
gboolean   file_search_reading(void);        /* more may turn up: ask again in a moment */
void       file_search_end(void);            /* the search box is gone */
void       file_search_shutdown(void);

GtkWidget *file_search_row(const FileHit *hit);             /* a GtkListBoxRow, with its "path" */
GIcon     *file_search_icon(const FileHit *hit);
gchar     *file_search_folder(const FileHit *hit);          /* where it is, as people write it: ~/Documents */
gboolean   file_search_open(const gchar *path, GError **error);
gchar     *file_search_fold(const gchar *text);             /* lower case and without accents */
#endif
