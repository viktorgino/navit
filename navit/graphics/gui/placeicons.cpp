#include "placeicons.h"

#include <QFile>
#include <QLatin1StringView>
#include <QRegularExpression>

#include "graphics.h"
#include "place_pins.h"

QUrl icon_asset(const char *name) {
    return QUrl(QStringLiteral("qrc:/NavitGUI/assets/%1.svg").arg(QLatin1StringView(name)));
}

/** The file that a layout names for a type, empty if it has a pin or if there is no such file. The map only chooses one
 * of the icons of Navit, it can't name other files. */
static QString file_of_layout(Layout &layout, ItemType type, QString custom_icon) {
    static const QRegularExpression path(QStringLiteral(R"([/\\:$])"));
    if (!type.isCustomPoi() || custom_icon.contains(path)) custom_icon.clear();
    for (LayoutLayer &layer : layout.getLayers()) {
        for (LayoutItemGraph &itemgra : layer.getItemgraphs()) {
            if (!itemgra.getItemTypes().contains(type)) continue;
            for (const auto &element : itemgra.getElements()) {
                if (element->getType() != LayoutElementType::Icon) continue;
                auto &layout_icon = static_cast<LayoutIcon &>(*element);
                if (layout_icon.isPin(type)) return {};
                QString icon = layout_icon.getSrc();
                if (!custom_icon.isEmpty()) icon = icon.isEmpty() ? custom_icon : icon.replace("%s", custom_icon);
                if (icon.isEmpty() || icon.contains(QLatin1StringView("%s"))) continue;
                /* there is one for all of them, the ones with another format have a fixed size */
                const QString file = Graphics::icon_path(icon.left(icon.lastIndexOf('.')) + ".svg");
                return QFile::exists(file) ? file : QString();
            }
        }
    }
    return {};
}

QUrl icon_of_kind(Layout *layout, ItemType type, const QString &tag, const QString &custom_icon) {
    const PlaceIcons &icons = PlaceIcons::instance();
    if (layout && type != type_none) {
        const QString file = file_of_layout(*layout, type, custom_icon);
        if (!file.isEmpty()) return QUrl::fromLocalFile(file);
    }
    static Layout usual;
    return QUrl(PlaceIcons::pin(icons.find(type, tag), icons.colors(layout ? *layout : usual)).url());
}

QUrl icon_of_place(Layout *layout, const FoundPlace &place) {
    switch (place.kind) {
        case FoundPlace::Kind::Town:
            return icon_asset("ionicons/md-business");
        case FoundPlace::Kind::Street:
            return icon_asset("ionicons/md-map");
        case FoundPlace::Kind::House:
            return icon_asset("ionicons/md-home");
        case FoundPlace::Kind::Postcode:
            return icon_asset("ionicons/md-mail");
        case FoundPlace::Kind::Coordinates:
            return icon_asset("ionicons/md-locate");
        case FoundPlace::Kind::Saved:
            return {};
        case FoundPlace::Kind::Poi:
            break;
    }
    return icon_of_kind(layout, place.item, place.tag, place.icon);
}
