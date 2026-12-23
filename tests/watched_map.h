#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>

#include "core/map_set.h"

/**
 * @brief Reads another map, and ends the program if somebody uses this one after it was closed
 *
 * What it reads is only wrong sometimes then, and nobody would notice it. All objects can be used by several threads
 * at the same time.
 */
class WatchedMap : public MapDriver {
   public:
    /** What the test knows about its maps, also after they were closed */
    struct Counts {
        std::atomic<int> opened = 0, closed = 0;
        int open() const { return opened - closed; }
    };

    WatchedMap(Map map, std::shared_ptr<Counts> counts) : m_map(std::move(map)), m_counts(std::move(counts)) {
        ++m_counts->opened;
    }
    ~WatchedMap() override {
        if (m_state->readers > 0) qFatal("A map was closed while somebody has read it");
        m_state->closed = true;
        ++m_counts->closed;
    }

    static Map open(const MapOptions &options, const std::shared_ptr<Counts> &counts) {
        Map map = Map::open(options);
        return map ? Map(std::make_shared<WatchedMap>(std::move(map), counts), options) : Map();
    }

    enum projection projection() const override { return m_map.projection(); }
    bool supports(MapUse use) const override { return m_map.driver().supports(use); }
    bool hasTiledSea() const override { return m_map.driver().hasTiledSea(); }
    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &selection) const override {
        return wrap(m_map.driver().read(selection));
    }
    std::unique_ptr<ItemReader> search(const MapSearchQuery &query) const override {
        return wrap(m_map.driver().search(query));
    }

   private:
    struct State {
        std::atomic<bool> closed = false;
        std::atomic<int> readers = 0;

        void check() const {
            if (closed) qFatal("A map is used after it was closed");
        }
    };

    class Reader : public ItemReader {
       public:
        Reader(MapId map, std::unique_ptr<ItemReader> reader, std::shared_ptr<State> state)
            : ItemReader(map), m_state(std::move(state)), m_reader(std::move(reader)) {
            ++m_state->readers;
        }
        ~Reader() override {
            m_state->check();
            m_reader.reset();
            --m_state->readers;
        }

        Step next() override {
            m_state->check();
            const Step ret = m_reader->next();
            if (ret == Step::Item) update();
            return ret;
        }
        bool find(ItemId id) override {
            m_state->check();
            if (!m_reader->find(id)) return false;
            update();
            return true;
        }
        std::span<const Point2i> coords() override {
            m_state->check();
            return m_reader->coords();
        }
        bool attribute(enum attr_type type, std::size_t &position, Attribute &result) override {
            m_state->check();
            return m_reader->attribute(type, position, result);
        }
        std::optional<CoordRect> cutAt() const override {
            m_state->check();
            return m_reader->cutAt();
        }

       private:
        std::shared_ptr<State> m_state;
        std::unique_ptr<ItemReader> m_reader;

        void update() {
            const MapId map = m_item.map;
            m_item = m_reader->item();
            m_item.map = map;
        }
    };

    Map m_map;
    std::shared_ptr<Counts> m_counts;
    std::shared_ptr<State> m_state = std::make_shared<State>();

    std::unique_ptr<ItemReader> wrap(std::unique_ptr<ItemReader> reader) const {
        return reader ? std::make_unique<Reader>(id(), std::move(reader), m_state) : nullptr;
    }
};
