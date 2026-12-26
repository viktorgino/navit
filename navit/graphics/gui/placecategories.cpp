#include "placecategories.h"

#include <algorithm>
#include <utility>

#include "core/place_texts.h"
#include "navithelper.h"
#include "placeicons.h"

/** The ones after them are parts of these, like cafés, or nobody looks for them while he drives */
static constexpr std::size_t max_categories = 10;

PlaceCategories::PlaceCategories(QObject *parent) : QObject(parent) {
    connect(&m_service, &SearchService::categoriesFound, this, [this](const QStringList &ids) {
        m_ids = ids;
        show();
    });
}

void PlaceCategories::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    if (m_navit) disconnect(&m_navit->getNavit().getSignals(), nullptr, this, nullptr);
    m_service.cancel();
    m_navit = navit;
    m_maps.reset();
    if (!navit) return;
    /* nobody has seen them before the first update(), and it is too early to read the maps then */
    connect(&navit->getNavit().getSignals(), &NavitSignals::mapsChanged, this, [this] {
        if (m_maps) update();
    });
    connect(&navit->getNavit().getSignals(), &NavitSignals::layoutChanged, this, &PlaceCategories::show);
}

void PlaceCategories::update() {
    if (!m_navit) return;
    std::vector<Map> maps = NavitHelper::mapFiles(m_navit->getNavit(), MapUse::Search);
    std::vector<MapId> ids(maps.size());
    std::ranges::transform(maps, ids.begin(), &Map::id);
    if (m_maps == ids) return show();
    m_maps = std::move(ids);
    m_service.findCategories(std::move(maps), max_categories);
}

/** Also if there is only another language or another layout */
void PlaceCategories::show() {
    Layout *layout = m_navit ? m_navit->getNavit().getCurrentLayout() : nullptr;
    QVariantList list;
    for (const QString &id : std::as_const(m_ids)) {
        const QString name = category_title(id);
        /* somebody has added it to the file */
        if (name.isEmpty()) continue;
        list << QVariantMap{{"id", id}, {"name", name}, {"icon", icon_of_kind(layout, type_none, category_tag(id))}};
    }
    if (std::exchange(m_list, list) != list) emit listChanged();
}
