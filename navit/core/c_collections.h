#pragma once

#ifdef __cplusplus
extern "C" {
#endif

    /**
     * Doubly linked list of the C code. NULL is an empty list. The functions that change a list return its new start.
     * They don't own the data.
     */
    struct c_list {
        void *data;
        struct c_list *next;
        struct c_list *prev;
    };

    struct c_list *c_list_append(struct c_list *list, void *data);
    struct c_list *c_list_prepend(struct c_list *list, void *data);
    struct c_list *c_list_copy(const struct c_list *list);
    struct c_list *c_list_find(struct c_list *list, const void *data);
    /** Remove the first element with the data, if there is one */
    struct c_list *c_list_remove(struct c_list *list, const void *data);
    struct c_list *c_list_remove_all(struct c_list *list, const void *data);
    struct c_list *c_list_delete_link(struct c_list *list, struct c_list *link);
    /** @param free_data Called with the data of all elements, can be NULL */
    void c_list_free(struct c_list *list, void (*free_data)(void *data));

    /** Hash table of the C code */
    struct c_hash;
    typedef unsigned int (*c_hash_func)(const void *key);
    typedef int (*c_hash_equal_func)(const void *a, const void *b);

    /** @param free_key Called with the keys that aren't used any more, can be NULL */
    struct c_hash *c_hash_new(c_hash_func hash, c_hash_equal_func equal, void (*free_key)(void *key));
    void c_hash_destroy(struct c_hash *hash);
    /** Set the value of a key. The key that is already in the table is kept, and the new one freed. */
    void c_hash_insert(struct c_hash *hash, void *key, void *value);
    /** @return NULL without a value */
    void *c_hash_lookup(const struct c_hash *hash, const void *key);
    /** @return If there was a value */
    int c_hash_remove(struct c_hash *hash, const void *key);

    unsigned int c_hash_string(const void *key);
    int c_hash_string_equal(const void *a, const void *b);
    unsigned int c_hash_pointer(const void *key);
    int c_hash_pointer_equal(const void *a, const void *b);

    /** Lock that a thread can take several times */
    struct c_mutex;
    struct c_mutex *c_mutex_new(void);
    void c_mutex_destroy(struct c_mutex *mutex);
    void c_mutex_lock(struct c_mutex *mutex);
    void c_mutex_unlock(struct c_mutex *mutex);

#ifdef __cplusplus
}
#endif
