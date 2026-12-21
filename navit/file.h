/**
 * Navit, a modular navigation system.
 * Copyright (C) 2005-2008 Navit Team
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Library General Public License
 * version 2 as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Library General Public License for more details.
 *
 * You should have received a copy of the GNU Library General Public
 * License along with this program; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 */

#ifndef NAVIT_FILE_H
#define NAVIT_FILE_H

#ifdef __cplusplus
extern "C" {
#endif

    /**
     * A file that is read by offset. The functions can be called from several threads.
     *
     * Data that is read is either a part of the mapped file, in the cache or allocated. That's why it always has to be
     * freed with file_data_free().
     */
    struct file {
        unsigned char *begin; /**< The mapped file, NULL if it isn't mapped */
        unsigned char *end;
        long long size;
        char *name;
        int cache; /**< Whether data is kept in the cache */
    };

    struct attr;

    /* prototypes */
    struct file *file_create(const char *name, struct attr **options);
    void file_destroy(struct file *f);
    long long file_size(struct file *file);
    int file_mmap(struct file *file);
    int file_version(struct file *file, int mode);

    unsigned char *file_data_read(struct file *file, long long offset, int size);
    unsigned char *file_data_read_method(struct file *file, long long offset, int size, int size_uncomp, int method);
    int file_data_write(struct file *file, long long offset, int size, const void *data);
    void file_data_flush(struct file *file, long long offset, int size);
    void file_data_free(struct file *file, unsigned char *data);
    void file_data_remove(struct file *file, unsigned char *data);
    int file_get_contents(const char *name, unsigned char **buffer, int *size);

    int file_request(struct file *f, struct attr **options);
    char *file_http_header(struct file *f, const char *header);
    unsigned char *file_data_read_special(struct file *file, int size, int *size_ret);

    int file_exists(const char *name);
    int file_is_dir(const char *name);
    int file_is_reg(const char *name);
    int file_mkdir(const char *name, int pflag);

    struct file_wordexp *file_wordexp_new(const char *pattern);
    int file_wordexp_get_count(struct file_wordexp *wexp);
    char **file_wordexp_get_array(struct file_wordexp *wexp);
    void file_wordexp_destroy(struct file_wordexp *wexp);

    int file_set_cache_size(int cache_size);
    void file_init(void);
    void file_deinit(void);
    /* end of prototypes */

#ifdef __cplusplus
}
#endif

#endif
