#include "file-search.h"
#include <dirent.h>
#include <string.h>
#include <sys/stat.h>

#define FS_MAX_ENTRIES 300000
#define FS_MAX_DEPTH   16
#define FS_FRESH_US    (60 * G_USEC_PER_SEC)               /* after that the names are read again */
#define FS_KEEP_S      180                                 /* without a search box they go after this */

typedef struct {
    const gchar *path, *key;                               /* key: the folded name */
    guint8       depth, dir;
} Entry;

typedef struct {
    gint          refs;                                    /* the reader has one, we have one */
    gint          stop;
    GMutex        lock;
    GArray       *entries;                                 /* of Entry */
    GStringChunk *text;
    gint          done;
    gint64        when;
} Index;

static Index *g_index = NULL;                              /* the one that answers */
static Index *g_next = NULL;                               /* being read, while the old one still answers */
static guint  g_drop_id = 0;

static void index_unref(Index *ix) {
    if (!ix || !g_atomic_int_dec_and_test(&ix->refs)) return;
    g_array_free(ix->entries, TRUE);
    g_string_chunk_free(ix->text);
    g_mutex_clear(&ix->lock);
    g_free(ix);
}
static void index_leave(Index **ix) {
    if (!*ix) return;
    g_atomic_int_set(&(*ix)->stop, 1);
    index_unref(*ix);
    *ix = NULL;
}

gchar *file_search_fold(const gchar *text) {
    if (!text) return g_strdup("");
    if (g_str_is_ascii(text)) return g_ascii_strdown(text, -1);
    gchar *valid = g_utf8_make_valid(text, -1);
    gchar *apart = g_utf8_normalize(valid, -1, G_NORMALIZE_ALL);
    GString *out = g_string_new(NULL);
    for (const gchar *p = apart ? apart : valid; *p; p = g_utf8_next_char(p)) {
        const gunichar c = g_utf8_get_char(p);
        if (c >= 0x300 && c <= 0x36f) continue;            /* the accents, which now stand by themselves */
        g_string_append_unichar(out, c);
    }
    gchar *low = g_utf8_casefold(out->str, -1);
    g_string_free(out, TRUE);
    g_free(apart);
    g_free(valid);
    return low;
}

typedef struct { gchar *path; gint depth; } Folder;

static gboolean folder_is_noise(const gchar *name) {
    return strcmp(name, "node_modules") == 0 || strcmp(name, "__pycache__") == 0 || strcmp(name, "lost+found") == 0;
}

/* Folder by folder, the near ones first. Hidden ones, links and other disks (a mounted server
   could take minutes) are left out. */
static gpointer index_read(gpointer data) {
    Index *ix = data;
    struct stat st;
    const gchar *home = g_get_home_dir();
    GQueue todo = G_QUEUE_INIT;
    guint total = 0;
    if (stat(home, &st) == 0) {
        const dev_t disk = st.st_dev;
        Folder *f = g_new0(Folder, 1);
        f->path = g_strdup(home);
        g_queue_push_tail(&todo, f);
        while ((f = g_queue_pop_head(&todo))) {
            DIR *d = g_atomic_int_get(&ix->stop) || total >= FS_MAX_ENTRIES ? NULL : opendir(f->path);
            if (d && f->depth > 0 && (fstat(dirfd(d), &st) != 0 || st.st_dev != disk)) { closedir(d); d = NULL; }
            if (d) {
                GPtrArray *paths = g_ptr_array_new_with_free_func(g_free), *keys = g_ptr_array_new_with_free_func(g_free);
                GByteArray *dirs = g_byte_array_new();
                struct dirent *e;
                while ((e = readdir(d)) && total < FS_MAX_ENTRIES) {
                    if (e->d_name[0] == '.') continue;
                    gchar *path = g_build_filename(f->path, e->d_name, NULL);
                    guint8 dir = e->d_type == DT_DIR;
                    gboolean ok = dir || e->d_type == DT_REG;
                    if (e->d_type == DT_UNKNOWN && lstat(path, &st) == 0) {
                        dir = S_ISDIR(st.st_mode);
                        ok = dir || S_ISREG(st.st_mode);
                    }
                    if (!ok || (dir && folder_is_noise(e->d_name))) { g_free(path); continue; }
                    if (dir && f->depth + 1 < FS_MAX_DEPTH) {
                        Folder *sub = g_new0(Folder, 1);
                        sub->path = g_strdup(path);
                        sub->depth = f->depth + 1;
                        g_queue_push_tail(&todo, sub);
                    }
                    g_ptr_array_add(paths, path);
                    g_ptr_array_add(keys, file_search_fold(e->d_name));
                    g_byte_array_append(dirs, &dir, 1);
                    total++;
                }
                closedir(d);
                g_mutex_lock(&ix->lock);
                for (guint i = 0; i < paths->len; i++) {
                    const Entry n = { g_string_chunk_insert(ix->text, paths->pdata[i]), g_string_chunk_insert(ix->text, keys->pdata[i]),
                                      (guint8)f->depth, dirs->data[i] };
                    g_array_append_val(ix->entries, n);
                }
                g_mutex_unlock(&ix->lock);
                g_ptr_array_unref(paths);
                g_ptr_array_unref(keys);
                g_byte_array_unref(dirs);
            }
            g_free(f->path);
            g_free(f);
        }
    }
    g_atomic_int_set(&ix->done, 1);
    index_unref(ix);
    return NULL;
}

void file_search_begin(void) {
    if (g_drop_id) { g_source_remove(g_drop_id); g_drop_id = 0; }
    if (g_next || (g_index && g_get_monotonic_time() - g_index->when < FS_FRESH_US)) return;
    Index *ix = g_new0(Index, 1);
    ix->refs = 2;
    g_mutex_init(&ix->lock);
    ix->entries = g_array_new(FALSE, FALSE, sizeof(Entry));
    ix->text = g_string_chunk_new(64 * 1024);
    ix->when = g_get_monotonic_time();
    if (g_index) g_next = ix; else g_index = ix;
    g_thread_unref(g_thread_new("file-search", index_read, ix));
}

static void index_turn(void) {                             /* the new one is complete */
    if (!g_next || !g_atomic_int_get(&g_next->done)) return;
    index_leave(&g_index);
    g_index = g_next;
    g_next = NULL;
}
gboolean file_search_reading(void) {
    index_turn();
    return g_next || (g_index && !g_atomic_int_get(&g_index->done));
}

static void hit_free(gpointer d) {
    FileHit *h = d;
    g_free(h->path);
    g_free(h);
}

typedef struct { const Entry *e; gint rank; gsize len; } Found;
static gint found_cmp(const Found *a, const Found *b) {
    if (a->rank != b->rank) return a->rank - b->rank;
    if (a->e->depth != b->e->depth) return a->e->depth - b->e->depth;
    if (a->len != b->len) return a->len < b->len ? -1 : 1;
    return strcmp(a->e->path, b->e->path);
}
static gint key_rank(const gchar *key, const gchar *word) {
    const gchar *at = strstr(key, word);
    if (!at) return -1;
    if (at == key) return 0;
    for (; at; at = strstr(at + 1, word)) if (strchr(" _-.,()[]+&", at[-1])) return 1;
    return 2;
}

GPtrArray *file_search_find(const gchar *text, gint max) {
    GPtrArray *out = g_ptr_array_new_with_free_func(hit_free);
    index_turn();
    if (!g_index || max < 1) return out;
    gchar *fold = file_search_fold(text);
    gchar **words = g_strsplit_set(g_strstrip(fold), " \t", -1);
    if (g_utf8_strlen(fold, -1) >= 2) {                    /* one letter would find everything */
        Found *best = g_new0(Found, max);
        gint n = 0;
        g_mutex_lock(&g_index->lock);
        for (guint i = 0; i < g_index->entries->len; i++) {
            const Entry *e = &g_array_index(g_index->entries, Entry, i);
            gint rank = -1;
            gboolean all = TRUE;
            for (gint w = 0; words[w] && all; w++) {
                if (!words[w][0]) continue;
                const gint r = key_rank(e->key, words[w]);
                if (r < 0) all = FALSE;
                else if (rank < 0) rank = r;
            }
            if (!all || rank < 0) continue;
            const Found f = { e, rank, strlen(e->key) };
            if (n == max && found_cmp(&f, &best[n - 1]) >= 0) continue;
            gint at = n < max ? n++ : n - 1;
            for (; at > 0 && found_cmp(&f, &best[at - 1]) < 0; at--) best[at] = best[at - 1];
            best[at] = f;
        }
        for (gint i = 0; i < n; i++) {
            FileHit *h = g_new0(FileHit, 1);
            h->path = g_strdup(best[i].e->path);
            h->dir = best[i].e->dir;
            h->rank = best[i].rank;
            g_ptr_array_add(out, h);
        }
        g_mutex_unlock(&g_index->lock);
        g_free(best);
    }
    g_strfreev(words);
    g_free(fold);
    return out;
}

static gboolean index_drop(gpointer d) {
    (void)d;
    g_drop_id = 0;
    index_leave(&g_next);
    index_leave(&g_index);
    return G_SOURCE_REMOVE;
}
void file_search_end(void) {
    if (!g_drop_id && (g_index || g_next)) g_drop_id = g_timeout_add_seconds(FS_KEEP_S, index_drop, NULL);
}
void file_search_shutdown(void) {
    if (g_drop_id) { g_source_remove(g_drop_id); g_drop_id = 0; }
    index_drop(NULL);
}

GIcon *file_search_icon(const FileHit *hit) {
    if (hit->dir) return g_themed_icon_new("folder");
    gchar *type = g_content_type_guess(hit->path, NULL, 0, NULL);
    GIcon *ic = g_content_type_get_icon(type);
    g_free(type);
    return ic;
}
gchar *file_search_folder(const FileHit *hit) {
    gchar *dir = g_path_get_dirname(hit->path), *out;
    const gchar *home = g_get_home_dir();
    const gsize n = strlen(home);
    if (strncmp(dir, home, n) == 0 && (dir[n] == '\0' || dir[n] == '/')) out = g_strconcat("~", dir + n, NULL);
    else out = g_strdup(dir);
    g_free(dir);
    gchar *show = g_filename_display_name(out);
    g_free(out);
    return show;
}
GtkWidget *file_search_row(const FileHit *hit) {
    GtkWidget *row = gtk_list_box_row_new(), *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *txt = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GIcon *ic = file_search_icon(hit);
    GtkWidget *img = gtk_image_new_from_gicon(ic, GTK_ICON_SIZE_DND);
    gtk_image_set_pixel_size(GTK_IMAGE(img), 28);
    g_object_unref(ic);
    gchar *name = g_filename_display_basename(hit->path), *dir = file_search_folder(hit);
    GtkWidget *a = gtk_label_new(name), *b = gtk_label_new(NULL);
    gchar *mk = g_markup_printf_escaped("<small>%s</small>", dir);
    gtk_label_set_markup(GTK_LABEL(b), mk);
    gtk_label_set_xalign(GTK_LABEL(a), 0.0);
    gtk_label_set_xalign(GTK_LABEL(b), 0.0);
    gtk_label_set_ellipsize(GTK_LABEL(a), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_ellipsize(GTK_LABEL(b), PANGO_ELLIPSIZE_MIDDLE);
    gtk_style_context_add_class(gtk_widget_get_style_context(b), "dim-label");
    gtk_box_pack_start(GTK_BOX(txt), a, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(txt), b, FALSE, FALSE, 0);
    gtk_widget_set_valign(txt, GTK_ALIGN_CENTER);
    gtk_box_pack_start(GTK_BOX(box), img, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), txt, TRUE, TRUE, 0);
    g_object_set(box, "margin-start", 8, "margin-end", 8, "margin-top", 4, "margin-bottom", 4, NULL);
    gtk_container_add(GTK_CONTAINER(row), box);
    gtk_style_context_add_class(gtk_widget_get_style_context(row), "app-grid-tile");
    g_object_set_data_full(G_OBJECT(row), "path", g_strdup(hit->path), g_free);
    gchar *full = g_filename_display_name(hit->path);
    gtk_widget_set_tooltip_text(row, full);
    g_free(full); g_free(mk); g_free(name); g_free(dir);
    gtk_widget_show_all(row);
    return row;
}
gboolean file_search_open(const gchar *path, GError **error) {
    gchar *uri = g_filename_to_uri(path, NULL, error);
    if (!uri) return FALSE;
    GdkAppLaunchContext *ctx = gdk_display_get_app_launch_context(gdk_display_get_default());
    gdk_app_launch_context_set_timestamp(ctx, gtk_get_current_event_time());
    const gboolean ok = g_app_info_launch_default_for_uri(uri, G_APP_LAUNCH_CONTEXT(ctx), error);
    g_object_unref(ctx);
    g_free(uri);
    return ok;
}
