#include "map_style.h"

#include <algorithm>

#include <QFileInfo>
#include <QHash>
#include <QMutex>

#include "place_pins.h"
#include "tile_builder.h"

/** The layouts use the units of the CPU renderer, see GraphicsQt::font_new */
static int text_pixels(int text_size) { return text_size * 20 * 400 / 72 / 64; }

QString MapStyle::iconFile(const QString &name) {
    if (name.isEmpty() || name.contains("%s")) return {};
    static QMutex mutex;
    static QHash<QString, QString> files;
    QMutexLocker locker(&mutex);
    if (const auto it = files.constFind(name); it != files.constEnd()) return *it;

    const QString path = name.contains('/') ? name : qEnvironmentVariable("NAVIT_SHAREDIR") + "/icons/" + name;
    const QFileInfo info(path);
    const QString base = info.path() + '/' + info.completeBaseName();
    for (const QString &file : {base + ".svg", path, base + ".png"}) {
        if (QFileInfo(file).isFile()) return files[name] = file;
    }
    return files[name] = QString();
}

static MapStyle::Element style_element(LayoutItemGraphElement &element, Layout &layout) {
    MapStyle::Element ret{.type = element.getType(), .color = element.getColor(), .oneway = element.getOneway() != 0};
    ret.textSize = text_pixels(element.getTextSize());
    switch (element.getType()) {
        case LayoutElementType::Polyline: {
            auto &line = static_cast<LayoutPolyline &>(element);
            ret.width = std::max(line.getWidth(), 1);
            const QVector<int> &dash = line.getDash();
            if (!dash.isEmpty()) {
                ret.dash = std::max(dash[0], 1);
                ret.gap = std::max(dash.value(1, dash[0]), 1);
                ret.dashOffset = line.getOffset();
            }
            break;
        }
        case LayoutElementType::Arrows:
            ret.width = static_cast<LayoutArrows &>(element).getWidth();
            break;
        case LayoutElementType::Circle: {
            auto &circle = static_cast<LayoutCircle &>(element);
            ret.radius = circle.getRadius();
            ret.halo = circle.getBackgroundColor();
            break;
        }
        case LayoutElementType::Text:
            ret.halo = static_cast<LayoutText &>(element).getBackgroundColor();
            break;
        case LayoutElementType::Icon: {
            auto &icon = static_cast<LayoutIcon &>(element);
            ret.icon = icon.getSrc();
            ret.iconSize = layout.iconSize(icon);
            break;
        }
        default:
            break;
    }
    return ret;
}

static void add_pins(
    MapStyle &style, const std::vector<item_type> &types, const LayoutIcon &icon, const PinColors &colors) {
    for (const item_type type : types) {
        if (!icon.isPin(type)) continue;
        if (const std::optional<PlacePin> pin = PlaceIcons::instance().pin(type, colors))
            style.pins[type] = {.url = pin->url(), .is_small = pin->is_small};
    }
}

/** If the layout only has a colour for the roofs, the walls fit to it */
static BuildingColors building_colors(const Layout &layout) {
    BuildingColors ret = BuildingColors::usual(layout.isDark());
    const QHash<QString, QColor> &colors = layout.getBuildingColors();
    if (const QColor roof = colors["roof"]; roof.isValid()) ret = {.roof = roof, .wall = roof, .plan = roof};
    if (const QColor wall = colors["wall"]; wall.isValid()) ret.wall = wall;
    return ret;
}

/** What the layout draws at the place of a building where they have no height */
static QColor building_plan_color(const MapStyle &style) {
    QColor ret = style.background;
    for (const MapStyle::Group &group : style.groups) {
        if (!group.isVisible(TileBuilder::min_building_lod) || !std::ranges::count(group.types, type_poly_building))
            continue;
        for (const MapStyle::Element &element : group.elements) {
            if (element.type == LayoutElementType::Polygon) ret = element.color;
        }
    }
    return ret;
}

std::shared_ptr<const MapStyle> MapStyle::fromLayout(Layout &layout) {
    auto style = std::make_shared<MapStyle>();
    style->background = layout.getColor();
    style->noMap = layout.noMapColor();
    style->buildings = building_colors(layout);
    if (layout.getUndergroundAlpha() > 0) style->undergroundAlpha = layout.getUndergroundAlpha();
    const PinColors pin_colors = PlaceIcons::instance().colors(layout);
    for (LayoutLayer &layer : layout.getLayers()) {
        if (!layer.getActive()) continue;
        for (LayoutItemGraph &graph : layer.getItemgraphs()) {
            Group &group = style->groups.emplace_back();
            group.orderMin = graph.getOrder()->getMin();
            group.orderMax = graph.getOrder()->getMax();
            group.types.assign(graph.getItemTypes().begin(), graph.getItemTypes().end());
            for (const std::unique_ptr<LayoutItemGraphElement> &element : graph.getElements()) {
                group.elements.push_back(style_element(*element, layout));
                if (element->getType() == LayoutElementType::Icon)
                    add_pins(*style, group.types, static_cast<const LayoutIcon &>(*element), pin_colors);
            }
        }
    }
    style->buildings.plan = building_plan_color(*style);
    return style;
}

std::size_t MapStyle::groupsUpToSea(int order) const {
    for (std::size_t i = groups.size(); i > 0; i--) {
        if (groups[i - 1].isVisible(order) && std::ranges::count(groups[i - 1].types, type_poly_water_tiled)) return i;
    }
    return 0;
}

std::unordered_set<int> MapStyle::visibleTypes(int lod) const {
    std::unordered_set<int> ret;
    for (const Group &group : groups) {
        if (lod >= group.orderMin && lod <= group.orderMax) ret.insert(group.types.begin(), group.types.end());
    }
    return ret;
}

float MapStyle::maxWidth(int lod) const {
    float ret = 0;
    for (const Group &group : groups) {
        if (lod < group.orderMin || lod > group.orderMax) continue;
        for (const Element &element : group.elements) ret = std::max(ret, element.width);
    }
    return ret;
}
