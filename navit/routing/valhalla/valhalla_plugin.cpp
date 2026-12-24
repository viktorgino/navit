#include "valhalla_plugin.h"

#include <mutex>
#include <stdexcept>
#include <utility>

#include <QFile>
#include <QFileInfo>
#include <QHash>

#include "core/logging.h"
#include "core/translations.h"
#include "route_engine.h"
#include "street_driver.h"
#include "tile_index.h"

namespace {

/** The names of the profiles in the manifest of a package, and in Valhalla */
const QHash<QString, std::string> costings{
    {"car", "auto"}, {"truck", "truck"}, {"motorcycle", "motorcycle"}, {"moped", "motor_scooter"},
    {"bus", "bus"},  {"taxi", "taxi"},   {"bicycle", "bicycle"},       {"pedestrian", "pedestrian"}};

QString message(TileIndexError error) {
    switch (error) {
        case TileIndexError::NoIndex:
            return Translations::translate("This is not a file with routing data.");
        case TileIndexError::TooManyTiles:
            return Translations::translate("The routing data is too large.");
        case TileIndexError::DamagedIndex:
        case TileIndexError::DamagedTile:
            return Translations::translate("The routing data is damaged.");
        case TileIndexError::OtherVersion:
            return Translations::translate("The routing data is for another version of Navit.");
        case TileIndexError::OtherDataset:
            return Translations::translate("The routing data doesn't belong to this map.");
    }
    return {};
}

RoutingAnswer failed(const QString &error) {
    RoutingAnswer ret;
    ret.error = error;
    return ret;
}

class ValhallaRoutingData : public NavitRoutingData {
   public:
    ValhallaRoutingData(std::unique_ptr<QFile> file, TileIndex index, QStringList profiles)
        : m_file(std::move(file)),
          m_index(std::move(index)),
          m_profiles(std::move(profiles)),
          m_streets(m_index.tiles) {}

    const MapDriver *streets() const override { return &m_streets; }

    RoutingDataInfo info() const override {
        return {QString::fromStdString(m_index.version), m_index.dataset, static_cast<int>(m_index.tiles.size())};
    }

    RoutingAnswer calculate(const RoutingQuery &query, const std::atomic<bool> *canceled) override {
        const auto costing = costings.constFind(query.profile);
        if (costing == costings.constEnd() || !m_profiles.contains(query.profile))
            return failed(Translations::translate("There is no routing data for this vehicle."));
        if (query.places.size() < 2)
            return failed(Translations::translate("The route needs a start and a destination."));
        std::vector<RouteEngine::Coordinate> places;
        for (const GeoCoord &place : query.places) places.emplace_back(place.lat, place.lng);

        try {
            std::unique_ptr<RouteEngine> engine = takeEngine();
            const RouteEngine::Result result = engine->calculate(
                places, *costing, [canceled] { return canceled && canceled->load(std::memory_order_relaxed); });
            giveBack(std::move(engine));
            return answer(result);
        } catch (const std::exception &error) {
            /* when the engine is created, or there isn't enough memory */
            qCWarning(lcRoute) << "Valhalla:" << error.what();
            return failed(Translations::translate("The route can't be calculated."));
        }
    }

   private:
    std::unique_ptr<QFile> m_file; /**< The tiles are in its memory, so it has to be destroyed last */
    const TileIndex m_index;
    const QStringList m_profiles;
    const StreetDriver m_streets;
    std::mutex m_mutex;
    /** Only one is kept: each of them has the memory that its longest route needed */
    std::unique_ptr<RouteEngine> m_idle;

    std::unique_ptr<RouteEngine> takeEngine() {
        {
            const std::lock_guard lock(m_mutex);
            if (m_idle) return std::move(m_idle);
        }
        return std::make_unique<RouteEngine>(m_index.tiles);
    }

    void giveBack(std::unique_ptr<RouteEngine> engine) {
        const std::lock_guard lock(m_mutex);
        std::swap(m_idle, engine);
    }

    static RoutingAnswer answer(const RouteEngine::Result &result) {
        RoutingAnswer ret;
        switch (result.status) {
            case RouteEngine::Status::Done:
                ret.status = RoutingAnswer::Status::Done;
                break;
            case RouteEngine::Status::Canceled:
                ret.status = RoutingAnswer::Status::Canceled;
                return ret;
            case RouteEngine::Status::NoStreet:
                return failed(Translations::translate(
                    "There is no street near the start or the destination in the routing data."));
            case RouteEngine::Status::NoRoute:
                return failed(Translations::translate("There is no route to the destination."));
            case RouteEngine::Status::TooFar:
                return failed(Translations::translate("The destination is too far away for this vehicle."));
            case RouteEngine::Status::Failed:
                qCWarning(lcRoute) << "Valhalla:" << result.error.c_str();
                return failed(Translations::translate("The route can't be calculated."));
        }
        ret.length = result.length;
        ret.duration = result.duration;
        ret.line.reserve(result.line.size());
        for (const auto &[lat, lng] : result.line) ret.line.push_back({lat, lng});
        for (const std::string &street : result.streets) ret.streets.append(QString::fromStdString(street));
        return ret;
    }
};

}  // namespace

std::unique_ptr<NavitRoutingData> ValhallaRoutingPlugin::open(const RoutingDataOptions &options, QString *error) {
    const auto fail = [&](const QString &text) {
        qCWarning(lcRoute) << "Can't use the routing data" << options.path << ":" << text;
        if (error) *error = text;
        return nullptr;
    };
    if (!QFileInfo(options.path).isFile())
        return fail(Translations::translate("The file with the routing data is missing."));
    auto file = std::make_unique<QFile>(options.path);
    if (!file->open(QIODevice::ReadOnly)) return fail(file->errorString());
    const qint64 size = file->size();
    if (size == 0) return fail(message(TileIndexError::NoIndex));
    const uchar *data = file->map(0, size);
    if (!data) return fail(file->errorString());

    try {
        TileIndex index = read_tile_index(
            {reinterpret_cast<const std::byte *>(data), static_cast<std::size_t>(size)},
            options.dataset ? std::optional<uint64_t>(*options.dataset) : std::nullopt);
        if (index.error) return fail(message(*index.error));
        return std::make_unique<ValhallaRoutingData>(std::move(file), std::move(index), options.profiles);
    } catch (const std::runtime_error &exception) {
        /* from StreetTiles */
        qCWarning(lcRoute) << exception.what();
        return fail(message(TileIndexError::DamagedTile));
    } catch (const std::exception &exception) {
        return fail(QString::fromLocal8Bit(exception.what()));
    }
}
