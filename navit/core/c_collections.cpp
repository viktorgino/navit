#include "core/c_collections.h"

#include <cstdint>
#include <functional>
#include <mutex>
#include <string_view>
#include <unordered_map>

#pragma region Lists

static c_list *last_link(c_list *list) {
    while (list && list->next) list = list->next;
    return list;
}

c_list *c_list_append(c_list *list, void *data) {
    c_list *last = last_link(list);
    c_list *link = new c_list{data, nullptr, last};
    if (!last) return link;
    last->next = link;
    return list;
}

c_list *c_list_prepend(c_list *list, void *data) {
    c_list *link = new c_list{data, list, nullptr};
    if (list) list->prev = link;
    return link;
}

c_list *c_list_copy(const c_list *list) {
    c_list *ret = nullptr, *last = nullptr;
    for (; list; list = list->next) {
        c_list *link = new c_list{list->data, nullptr, last};
        (last ? last->next : ret) = link;
        last = link;
    }
    return ret;
}

c_list *c_list_find(c_list *list, const void *data) {
    while (list && list->data != data) list = list->next;
    return list;
}

c_list *c_list_delete_link(c_list *list, c_list *link) {
    if (!link) return list;
    if (link->prev) link->prev->next = link->next;
    if (link->next) link->next->prev = link->prev;
    if (link == list) list = link->next;
    delete link;
    return list;
}

c_list *c_list_remove(c_list *list, const void *data) { return c_list_delete_link(list, c_list_find(list, data)); }

c_list *c_list_remove_all(c_list *list, const void *data) {
    for (c_list *link = list; link;) {
        c_list *next = link->next;
        if (link->data == data) list = c_list_delete_link(list, link);
        link = next;
    }
    return list;
}

void c_list_free(c_list *list, void (*free_data)(void *)) {
    while (list) {
        c_list *next = list->next;
        if (free_data) free_data(list->data);
        delete list;
        list = next;
    }
}

#pragma endregion
#pragma region Hash table

struct c_hash {
    struct Hash {
        c_hash_func function;
        std::size_t operator()(const void *key) const { return function(key); }
    };
    struct Equal {
        c_hash_equal_func function;
        bool operator()(const void *a, const void *b) const { return function(a, b) != 0; }
    };
    std::unordered_map<void *, void *, Hash, Equal> values;
    void (*free_key)(void *);
};

c_hash *c_hash_new(c_hash_func hash, c_hash_equal_func equal, void (*free_key)(void *)) {
    return new c_hash{decltype(c_hash::values)(16, c_hash::Hash{hash}, c_hash::Equal{equal}), free_key};
}

void c_hash_destroy(c_hash *hash) {
    if (!hash) return;
    if (hash->free_key) {
        /* the keys aren't used by the table while it is cleared */
        for (auto it = hash->values.begin(); it != hash->values.end();) {
            void *key = it->first;
            it = hash->values.erase(it);
            hash->free_key(key);
        }
    }
    delete hash;
}

void c_hash_insert(c_hash *hash, void *key, void *value) {
    const auto [it, inserted] = hash->values.insert_or_assign(key, value);
    if (!inserted && hash->free_key && it->first != key) hash->free_key(key);
}

void *c_hash_lookup(const c_hash *hash, const void *key) {
    const auto it = hash->values.find(const_cast<void *>(key));
    return it == hash->values.end() ? nullptr : it->second;
}

int c_hash_remove(c_hash *hash, const void *key) {
    const auto it = hash->values.find(const_cast<void *>(key));
    if (it == hash->values.end()) return 0;
    void *old = it->first;
    hash->values.erase(it);
    if (hash->free_key) hash->free_key(old);
    return 1;
}

unsigned int c_hash_string(const void *key) {
    return static_cast<unsigned int>(std::hash<std::string_view>{}(static_cast<const char *>(key)));
}

int c_hash_string_equal(const void *a, const void *b) {
    return std::string_view(static_cast<const char *>(a)) == static_cast<const char *>(b);
}

unsigned int c_hash_pointer(const void *key) {
    return static_cast<unsigned int>(reinterpret_cast<std::uintptr_t>(key));
}

int c_hash_pointer_equal(const void *a, const void *b) { return a == b; }

#pragma endregion
#pragma region Mutex

struct c_mutex {
    std::recursive_mutex mutex;
};

c_mutex *c_mutex_new() { return new c_mutex; }
void c_mutex_destroy(c_mutex *mutex) { delete mutex; }
void c_mutex_lock(c_mutex *mutex) { mutex->mutex.lock(); }
void c_mutex_unlock(c_mutex *mutex) { mutex->mutex.unlock(); }

#pragma endregion
