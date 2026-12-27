#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <iterator>
#include <map>
#include <numbers>
#include <thread>
#include <utility>
#include <vector>

#include "core/place_index.h"
#include "core/text_normaliser.h"

/** @brief An index in memory for the tests, with the rows in the order of their importance */
class MemoryPlaceIndex : public PlaceIndex {
   public:
    struct Entry {
        Row row;
        std::vector<House> houses = {};
        std::vector<Detail> details = {};
        std::vector<qint64> towns = {}; /**< Of a street, see Query::town */
    };

    std::vector<Entry> entries;
    std::map<QString, Postcode> postcodes; /**< By their code */
    std::atomic<bool> is_broken = false;   /**< Nothing can be read any more */
    std::size_t most_around = 1000;        /**< The limit of streetsAround() */
    /** Is called before each question of a search, for example to count them or to cancel */
    std::function<void()> asked = [] {};

    /** @brief Add a row with the next id
     * @return Only valid until the next one is added */
    Entry &add(Row row) {
        row.id = std::ssize(entries) + 1;
        return entries.emplace_back(std::move(row));
    }

    static double distance(const GeoCoord &a, const GeoCoord &b) {
        constexpr double degree = 111195;
        const double east = std::remainder(a.lng - b.lng, 360) * std::cos((a.lat + b.lat) / 360 * std::numbers::pi);
        return degree * std::hypot(a.lat - b.lat, east);
    }

    Rows find(const Query &query, const SearchStop &stop) const override {
        asked();
        if (query.words.empty()) return {};
        return collect(static_cast<std::size_t>(query.limit), stop, [&](const Entry &entry) {
            if (query.type && *query.type != entry.row.type) return false;
            if (query.town && std::ranges::find(entry.towns, *query.town) == entry.towns.end()) return false;
            if (query.around && distance(*query.around, entry.row.position) > 20'000) return false;
            return hasWords(entry.row, query.words);
        });
    }

    Rows nearest(const Nearest &query, const SearchStop &stop) const override {
        asked();
        const auto is_private = [](const Detail &detail) {
            return detail.key == "access" && QStringList{"private", "permit", "no"}.contains(detail.value);
        };
        Rows ret = collect(entries.size(), stop, [&](const Entry &entry) {
            if (!query.restricted && std::ranges::any_of(entry.details, is_private)) return false;
            return entry.row.type == query.type && (query.tags.isEmpty() || query.tags.contains(entry.row.tag)) &&
                   distance(query.center, entry.row.position) <= query.distance;
        });
        std::ranges::stable_sort(ret.rows, {}, [&](const Row &row) { return distance(query.center, row.position); });
        if (std::cmp_greater(ret.rows.size(), query.limit)) {
            ret.rows.resize(query.limit);
            ret.complete = false;
        }
        return ret;
    }

    Spots along(const Along &query, const SearchStop &stop) const override {
        asked();
        const auto is_private = [](const Detail &detail) {
            return detail.key == "access" && QStringList{"private", "permit", "no"}.contains(detail.value);
        };
        const Rows found = collect(entries.size(), stop, [&](const Entry &entry) {
            const GeoCoord &at = entry.row.position;
            if (entry.row.type != Type::Poi || std::ranges::any_of(entry.details, is_private)) return false;
            if (query.words.empty() ? !query.tags.contains(entry.row.tag) : !hasWords(entry.row, query.words))
                return false;
            return std::ranges::any_of(query.areas, [&](const auto &area) {
                const auto &[low, high] = area;
                return at.lat >= low.lat && at.lat <= high.lat && at.lng >= low.lng && at.lng <= high.lng;
            });
        });
        Spots ret{.spots = {}, .complete = found.complete};
        for (const Row &row : found.rows) ret.spots.push_back({row.id, row.position, !row.names.isEmpty()});
        return ret;
    }
    Rows rows(std::span<const qint64> ids, const SearchStop &stop) const override {
        return collect(entries.size(), stop, [&](const Entry &entry) {
            return std::ranges::find(ids, entry.row.id) != ids.end();
        });
    }

    Rows streetsAround(const GeoCoord &center, double max_distance, const SearchStop &stop) const override {
        asked();
        return collect(most_around, stop, [&](const Entry &entry) {
            return std::ranges::any_of(
                entry.houses, [&](const House &house) { return distance(center, house.position) <= max_distance; });
        });
    }

    std::vector<House> houses(std::span<const qint64> streets, const SearchStop &stop) const override {
        asked();
        return collectParts(streets, stop, &Entry::houses, &House::street);
    }
    std::vector<Detail> details(std::span<const qint64> pois, const SearchStop &stop) const override {
        return collectParts(pois, stop, &Entry::details, &Detail::poi);
    }

    std::optional<Postcode> postcode(const QString &code, int length, const SearchStop &stop) const override {
        asked();
        if (is_broken || stop.isDue()) return std::nullopt;
        std::optional<Postcode> ret;
        int count = 0;
        for (const auto &[whole, postcode] : postcodes) {
            if (whole.size() != length || !whole.startsWith(code)) continue;
            if (!ret) ret = Postcode{code, {}, postcode.district, postcode.town, postcode.county};
            if (whole == code) ret->name = postcode.name;
            ret->position.lat += postcode.position.lat;
            ret->position.lng += postcode.position.lng;
            count++;
        }
        if (ret) ret->count = count;
        if (ret) ret->position = {.lat = ret->position.lat / count, .lng = ret->position.lng / count};
        return ret;
    }

    bool vocabulary(const std::function<void(QStringView, int)> &found, const SearchStop &stop) const override {
        std::map<QString, int> counts;
        for (const Entry &entry : entries) {
            QStringList words = wordsOf(entry.row);
            words.removeDuplicates();
            for (const QString &word : words) counts[word]++;
        }
        for (const auto &[word, rows] : counts) {
            if (is_broken || stop.isDue()) return false;
            found(word, rows);
        }
        return !is_broken;
    }

    bool has(const QStringList &tags) const override {
        return !is_broken && std::ranges::any_of(entries, [&](const Entry &entry) {
            return entry.row.type == Type::Poi && tags.contains(entry.row.tag);
        });
    }

    bool hasHours(const SearchStop &) const override {
        return std::ranges::any_of(entries, [](const Entry &entry) {
            return std::ranges::any_of(entry.details, [](const Detail &detail) { return detail.key == "hours"; });
        });
    }

    bool failed() const override { return is_broken; }

   private:
    static QStringList wordsOf(const Row &row) {
        QStringList ret;
        for (const QString &name : row.names + row.context + QStringList{row.brand}) ret += normalised_words(name);
        return ret;
    }

    static bool hasWords(const Row &row, const std::vector<std::vector<Word>> &wanted) {
        const QStringList words = wordsOf(row);
        return std::ranges::all_of(wanted, [&](const std::vector<Word> &alternatives) {
            return std::ranges::any_of(alternatives, [&](const Word &alternative) {
                const QStringList parts = alternative.text.split(' ', Qt::SkipEmptyParts);
                return !parts.isEmpty() && std::ranges::all_of(parts, [&](const QString &part) {
                    return std::ranges::any_of(words, [&](const QString &word) {
                        return alternative.open && &part == &parts.back() ? word.startsWith(part) : word == part;
                    });
                });
            });
        });
    }

    template <class Predicate>
    Rows collect(std::size_t limit, const SearchStop &stop, Predicate predicate) const {
        Rows ret;
        for (const Entry &entry : entries) {
            if (is_broken || stop.isDue()) return {std::move(ret.rows), false};
            if (!predicate(entry)) continue;
            if (ret.rows.size() == limit) return {std::move(ret.rows), false};
            ret.rows.push_back(entry.row);
        }
        return ret;
    }

    /** Get the houses or the details of some rows */
    template <class Part>
    std::vector<Part> collectParts(
        std::span<const qint64> ids, const SearchStop &stop, std::vector<Part> Entry::*parts,
        qint64 Part::*owner) const {
        std::vector<Part> ret;
        for (const qint64 id : ids) {
            const auto entry = std::ranges::find(entries, id, [](const Entry &e) { return e.row.id; });
            if (is_broken || stop.isDue()) break;
            if (entry == entries.end()) continue;
            for (Part part : (*entry).*parts) {
                part.*owner = id;
                ret.push_back(std::move(part));
            }
        }
        return ret;
    }
};

/** @brief An index that waits in details() until somebody continues it */
class SlowPlaceIndex : public MemoryPlaceIndex {
   public:
    mutable std::atomic<int> waiting = 0; /**< How often somebody has asked */
    std::atomic<bool> may_go_on = false;

    std::vector<Detail> details(std::span<const qint64> pois, const SearchStop &stop) const override {
        waiting++;
        while (!may_go_on && !stop.isDue()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return MemoryPlaceIndex::details(pois, stop);
    }
};
