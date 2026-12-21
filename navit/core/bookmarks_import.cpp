#include "core/bookmarks_import.h"

#include <memory>

#include <QDir>
#include <QFile>

#include "core/bookmarks_store.h"
#include "core/logging.h"
#include "core/map_set.h"

extern "C" {
#include "attr.h"
#include "map.h"
}

namespace {
struct MapDeleter {
    void operator()(struct map *map) const { map_destroy(map); }
};
using MapPtr = std::unique_ptr<struct map, MapDeleter>;
}  // namespace

static MapPtr open_textfile(const QString &path) {
    if (!QFile::exists(path)) return nullptr;
    QByteArray type_text = "textfile", data_text = path.toUtf8();
    struct attr type{}, data{};
    type.type = attr_type;
    type.u.str = type_text.data();
    data.type = attr_data;
    data.u.str = data_text.data();
    struct attr *attrs[] = {&type, &data, nullptr};
    return MapPtr(map_new(nullptr, attrs));
}

/** The last line tells if the navigation was stopped */
static bool was_navigating(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    return !file.readAll().trimmed().endsWith("# navigation stopped");
}

void import_old_bookmarks(BookmarksStore &store, const QString &folder) {
    const QDir dir(folder);
    QList<SavedPlace> favourites, recents;
    std::optional<SavedDestination> destination;

    if (const MapPtr map = open_textfile(dir.filePath("bookmark.txt"))) {
        MapCursor cursor({Map(map.get())});
        while (MapItem *item = cursor.next()) {
            const std::optional<Point2i> position = item->position();
            if (item->type() == type_bookmark && position)
                favourites << SavedPlace{item->text(attr_label), to_geo(projection_mg, *position)};
        }
    }

    const QString destinations = dir.filePath("destination.txt");
    if (const MapPtr map = open_textfile(destinations)) {
        MapCursor cursor({Map(map.get())});
        while (MapItem *item = cursor.next()) {
            const ItemType type = item->type();
            if (type == type_former_destination) {
                /* the last one is at the end of the file */
                if (const std::optional<Point2i> position = item->position())
                    recents.prepend({item->text(attr_label), to_geo(projection_mg, *position)});
            }
            else if (type == type_former_itinerary || type == type_former_itinerary_part) {
                SavedDestination current;
                for (const Point2i &c : item->coords()) current.waypoints << to_geo(projection_mg, c);
                current.label = item->text(attr_label);
                destination = current;
            }
        }
        if (!was_navigating(destinations)) destination.reset();
    }

    if (!favourites.isEmpty() || !recents.isEmpty() || destination) {
        qCInfo(lcCore) << "Importing" << favourites.size() << "bookmarks and" << recents.size() << "destinations from"
                       << folder;
        store.import(favourites, recents, destination);
    }

    QFile center(dir.filePath("center.txt"));
    if (center.open(QIODevice::ReadOnly)) {
        const QByteArray text = center.readLine().trimmed();
        if (const std::optional<ParsedCoordinate> coordinate =
                parse_coordinate({text.constData(), size_t(text.size())}))
            store.setCenter(coordinate->geo);
    }
}
