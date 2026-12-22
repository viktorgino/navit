#include "core/bookmarks_import.h"

#include <QDir>
#include <QFile>

#include "core/bookmarks_store.h"
#include "core/logging.h"
#include "core/map_set.h"

static Map open_textfile(const QString &path) {
    return QFile::exists(path) ? Map::open({.type = "textfile", .path = path}) : Map();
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

    if (const Map map = open_textfile(dir.filePath("bookmark.txt"))) {
        MapCursor cursor({map});
        while (MapItem *item = cursor.next()) {
            const std::optional<Point2i> position = item->position();
            if (item->type() == type_bookmark && position)
                favourites << SavedPlace{item->text(attr_label), to_geo(projection_mg, *position)};
        }
    }

    const QString destinations = dir.filePath("destination.txt");
    if (const Map map = open_textfile(destinations)) {
        MapCursor cursor({map});
        while (MapItem *item = cursor.next()) {
            const ItemType type = item->type();
            if (type == type_former_destination) {
                /* the last one is at the end of the file */
                if (const std::optional<Point2i> position = item->position())
                    recents.prepend({item->text(attr_label), to_geo(projection_mg, *position)});
            }
            else if (type == type_former_itinerary || type == type_former_itinerary_part) {
                SavedDestination current;
                const QString label = item->text(attr_label);
                for (const Point2i &c : item->coords())
                    current.waypoints << SavedPlace{label, to_geo(projection_mg, c)};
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
