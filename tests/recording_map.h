#pragma once

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>

#include <QThread>

#include "core/map_set.h"

/**
 * @brief Reads another map, and remembers what was read by which thread
 *
 * All objects can be used by several threads at the same time.
 */
class RecordingMap : public MapDriver {
   public:
    struct Log {
        /** Called before each item, on the thread that reads it */
        std::function<void()> beforeItem = [] {};
        /** Nobody gets another item as long as a test has locked it, like on a slow disk */
        std::shared_mutex gate;

        void add() {
            {
                std::lock_guard lock(m_mutex);
                m_items[QThread::currentThreadId()]++;
            }
            beforeItem();
            std::shared_lock wait(gate);
        }
        /** The number of items, and of attempts to read more of them */
        int count() const {
            std::lock_guard lock(m_mutex);
            int ret = 0;
            for (const auto &[thread, items] : m_items) ret += items;
            return ret;
        }
        int count(Qt::HANDLE thread) const {
            std::lock_guard lock(m_mutex);
            const auto found = m_items.find(thread);
            return found == m_items.end() ? 0 : found->second;
        }

       private:
        mutable std::mutex m_mutex;
        std::map<Qt::HANDLE, int> m_items;
    };

    RecordingMap(const Map &map, std::shared_ptr<Log> log) : m_map(map), m_log(std::move(log)) {}

    enum projection projection() const override { return m_map.projection(); }
    bool hasTiledSea() const override { return m_map.driver().hasTiledSea(); }
    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &selection) const override {
        return wrap(m_map.driver().read(selection));
    }
    std::unique_ptr<ItemReader> search(const MapSearchQuery &query) const override {
        return wrap(m_map.driver().search(query));
    }

   private:
    class Reader : public ItemReader {
       public:
        Reader(MapId map, std::unique_ptr<ItemReader> reader, std::shared_ptr<Log> log)
            : ItemReader(map), m_reader(std::move(reader)), m_log(std::move(log)) {}

        Step next() override {
            m_log->add();
            const Step ret = m_reader->next();
            if (ret == Step::Item) update();
            return ret;
        }
        bool find(ItemId id) override {
            m_log->add();
            if (!m_reader->find(id)) return false;
            update();
            return true;
        }
        std::span<const Point2i> coords() override { return m_reader->coords(); }
        bool attribute(enum attr_type type, std::size_t &position, Attribute &result) override {
            return m_reader->attribute(type, position, result);
        }

       private:
        std::unique_ptr<ItemReader> m_reader;
        std::shared_ptr<Log> m_log;

        void update() {
            const MapId map = m_item.map;
            m_item = m_reader->item();
            m_item.map = map;
        }
    };

    Map m_map;
    std::shared_ptr<Log> m_log;

    std::unique_ptr<ItemReader> wrap(std::unique_ptr<ItemReader> reader) const {
        return reader ? std::make_unique<Reader>(id(), std::move(reader), m_log) : nullptr;
    }
};
