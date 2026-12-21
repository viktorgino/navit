#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

/**
 * @brief Compact array-backed indexed binary min-heap for shortest-path search
 *
 * Replaces legacy fib-1.1 with contiguous vectors: zero per-node heap allocations,
 * O(log V) push/decreaseKey/popMin, and better cache locality on road graphs.
 */
class IndexedMinHeap {
   public:
    struct Entry {
        uint32_t id = 0;
        int key = 0;
    };

    static constexpr uint32_t kInvalidPos = std::numeric_limits<uint32_t>::max();

    /** Prepare for state IDs in [0, maxId), reusing existing vector capacity */
    void reset(std::size_t maxId) {
        m_heap.clear();
        m_pos.assign(maxId, kInvalidPos);
    }

    bool empty() const { return m_heap.empty(); }
    std::size_t size() const { return m_heap.size(); }

    bool contains(uint32_t id) const { return id < m_pos.size() && m_pos[id] != kInvalidPos; }

    /** Insert id with key, or lower its key if already present with a larger key */
    void pushOrDecrease(uint32_t id, int key) {
        if (id >= m_pos.size()) m_pos.resize(static_cast<std::size_t>(id) + 1, kInvalidPos);
        const uint32_t pos = m_pos[id];
        if (pos == kInvalidPos) {
            const auto idx = static_cast<uint32_t>(m_heap.size());
            m_heap.push_back({id, key});
            m_pos[id] = idx;
            siftUp(idx);
        }
        else if (key < m_heap[pos].key) {
            m_heap[pos].key = key;
            siftUp(pos);
        }
    }

    /** Remove and return the entry with the smallest key (heap must be non-empty) */
    Entry popMin() {
        const Entry top = m_heap.front();
        m_pos[top.id] = kInvalidPos;
        if (m_heap.size() == 1) {
            m_heap.pop_back();
            return top;
        }
        m_heap.front() = m_heap.back();
        m_heap.pop_back();
        m_pos[m_heap.front().id] = 0;
        siftDown(0);
        return top;
    }

   private:
    std::vector<Entry> m_heap;
    std::vector<uint32_t> m_pos;

    void siftUp(uint32_t idx) {
        const Entry item = m_heap[idx];
        while (idx > 0) {
            const uint32_t parent = (idx - 1) >> 1;
            if (m_heap[parent].key <= item.key) break;
            m_heap[idx] = m_heap[parent];
            m_pos[m_heap[idx].id] = idx;
            idx = parent;
        }
        m_heap[idx] = item;
        m_pos[item.id] = idx;
    }

    void siftDown(uint32_t idx) {
        const auto n = static_cast<uint32_t>(m_heap.size());
        const Entry item = m_heap[idx];
        while (true) {
            uint32_t child = (idx << 1) + 1;
            if (child >= n) break;
            if (child + 1 < n && m_heap[child + 1].key < m_heap[child].key) ++child;
            if (item.key <= m_heap[child].key) break;
            m_heap[idx] = m_heap[child];
            m_pos[m_heap[idx].id] = idx;
            idx = child;
        }
        m_heap[idx] = item;
        m_pos[item.id] = idx;
    }
};
