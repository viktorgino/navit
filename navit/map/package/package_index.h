#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <string>

#include <QString>

#include "core/place_index.h"
#include "map/package/safe_database.h"

/**
 * @brief The search index of a map package, see search_schema.h for its tables
 *
 * The file is opened by the first search and not by the constructor, so that a package doesn't make the start of Navit
 * slower. If it can't be used, or if something can't be read later, nothing is found any more until Navit is started
 * again.
 */
class PackageIndex : public PlaceIndex {
   public:
    /** find() never returns more, whatever the limit is. The best result has to be among them, and each row can be on
     * another page of a slow disk. */
    static constexpr int max_found = 100;
    /** The same for what is around a position */
    static constexpr int max_around = 1000;

    /** Only against files that were made to be slow. An old SD card can need some hundred milliseconds for the first
     * questions, how long that is worth waiting for is up to the caller and its SearchStop. */
    static constexpr std::chrono::seconds default_time_limit{10};

    /** @param time_limit For each question, except to open the file and for the list of all words */
    explicit PackageIndex(QString path, std::chrono::milliseconds time_limit = default_time_limit);
    ~PackageIndex() override;

    Rows find(const Query &query, const SearchStop &stop) const override;
    Rows nearest(const Nearest &query, const SearchStop &stop) const override;
    Rows streetsAround(const GeoCoord &center, double distance, const SearchStop &stop) const override;
    std::vector<House> houses(std::span<const qint64> streets, const SearchStop &stop) const override;
    std::optional<Postcode> postcode(const QString &code, int length, const SearchStop &stop) const override;
    std::vector<Detail> details(std::span<const qint64> pois, const SearchStop &stop) const override;
    bool vocabulary(const std::function<void(QStringView, int)> &found, const SearchStop &stop) const override;
    bool has(const QStringList &tags) const override;
    bool failed() const override { return m_failed; }

   private:
    /** The numbers of some properties in the table `detail`, every file has other ones. None has 0. */
    struct Keys {
        qint64 brand = 0;
        qint64 operated_by = 0;
        qint64 access = 0;
    };
    class Connection;

    const QString m_path;
    const SafeDatabase::Limits m_limits;
    mutable std::atomic<bool> m_failed = false;
    mutable std::timed_mutex m_opening;               /**< Only for the first connection, which can take long */
    mutable std::mutex m_mutex;                       /**< For what follows */
    mutable std::shared_ptr<SafeDatabase> m_database; /**< The connection that stays open */
    mutable bool m_is_used = false;                   /**< Somebody searches with it */
    mutable Keys m_keys;                              /**< Doesn't change any more if there is a #m_database */

    /** @brief Open the file for the first time
     * @return `nullptr` if it can't be used, which is only final if it #m_failed. Then the reason is in the log. */
    std::shared_ptr<SafeDatabase> open(const SearchStop &stop, Keys &keys) const;
    /** @param query Finds rows, see the statements. Its other parameters are already set.
     * @return The places come before the streets, and those before the points of interest. Nothing if it had to stop.
     */
    static Rows read(SafeDatabase::Query &query, const Keys &keys);
    /** @brief Ask for something that belongs to some rows
     * @param function Gets the connection and each row. It returns `false` to stop. */
    template <class Function>
    void forEach(
        std::span<const qint64> ids, Type type, const std::string &statement, const SearchStop &stop,
        Function function) const;
};
