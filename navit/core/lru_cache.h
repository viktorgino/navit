#pragma once

#include <cstddef>
#include <functional>
#include <list>
#include <unordered_map>
#include <utility>

/**
 * @brief Keeps values until they need too much space, the least recently used ones are removed first
 *
 * A value that find() or insert() returns isn't removed until release() has been called for it. That's why the cache
 * can temporarily need more space than its capacity. It isn't thread-safe.
 */
template <typename Key, typename Value, typename Hash = std::hash<Key>>
class LruCache {
   public:
    class Entry {
       public:
        const Key key;
        Value value;

        Entry(const Key &key, Value value, std::size_t cost) : key(key), value(std::move(value)), m_cost(cost) {}
        std::size_t cost() const { return m_cost; }

       private:
        friend class LruCache;
        std::size_t m_cost;
        int m_users = 1;
        bool m_removed = false; /**< Will be deleted when nobody uses it anymore */
        typename std::list<Entry>::iterator m_position;
    };

    explicit LruCache(std::size_t capacity) : m_capacity(capacity) {}
    LruCache(const LruCache &) = delete;
    LruCache &operator=(const LruCache &) = delete;

    /** @return The entry, which has to be released, or nullptr */
    Entry *find(const Key &key) {
        const auto found = m_index.find(key);
        if (found == m_index.end()) {
            m_misses++;
            return nullptr;
        }
        m_hits++;
        Entry &entry = *found->second;
        if (!entry.m_users++) m_used.splice(m_used.begin(), m_unused, entry.m_position);
        return &entry;
    }

    /** Whether there is a value, this doesn't count as a use */
    bool contains(const Key &key) const { return m_index.contains(key); }

    /**
     * @brief Add a value, it replaces the one that has the same key
     *
     * @param cost The space it needs, in the unit of the capacity
     * @return The entry, which has to be released
     */
    Entry *insert(const Key &key, Value value, std::size_t cost) {
        remove(key);
        m_cost += cost;
        trim();
        Entry &entry = m_used.emplace_front(key, std::move(value), cost);
        entry.m_position = m_used.begin();
        m_index.emplace(key, entry.m_position);
        return &entry;
    }

    /** End the use of an entry. @return Whether somebody else still uses it */
    bool release(Entry *entry) {
        if (--entry->m_users) return true;
        if (entry->m_removed)
            m_used.erase(entry->m_position);
        else
            m_unused.splice(m_unused.begin(), m_used, entry->m_position);
        return false;
    }

    /** Remove a value. If it's in use, it isn't found anymore but remains valid until it is released */
    void remove(const Key &key) {
        const auto found = m_index.find(key);
        if (found == m_index.end()) return;
        const auto position = found->second;
        m_index.erase(found);
        m_cost -= position->m_cost;
        if (position->m_users)
            position->m_removed = true;
        else
            m_unused.erase(position);
    }

    void set_capacity(std::size_t capacity) {
        m_capacity = capacity;
        trim();
    }

    std::size_t capacity() const { return m_capacity; }
    std::size_t cost() const { return m_cost; }
    std::size_t size() const { return m_index.size(); }
    std::size_t hits() const { return m_hits; }
    std::size_t misses() const { return m_misses; }

   private:
    std::list<Entry> m_used;   /**< Entries that somebody uses, including removed ones */
    std::list<Entry> m_unused; /**< The most recently used entry is the first */
    std::unordered_map<Key, typename std::list<Entry>::iterator, Hash> m_index;
    std::size_t m_capacity;
    std::size_t m_cost = 0;
    std::size_t m_hits = 0, m_misses = 0;

    void trim() {
        while (m_cost > m_capacity && !m_unused.empty()) {
            const Entry &oldest = m_unused.back();
            m_cost -= oldest.m_cost;
            m_index.erase(oldest.key);
            m_unused.pop_back();
        }
    }
};
