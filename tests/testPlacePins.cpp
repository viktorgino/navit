/**
 * @file
 * @brief The pins of the places on the map: the table with their pictures, the layouts that use them, and how they are
 * drawn
 *
 * The CPU renderer draws them into its picture, see testGraphicsQt.cpp. A tap on one is in testMapSymbols.cpp.
 */

#include <QDir>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSet>
#include <QSvgRenderer>
#include <QTemporaryDir>
#include <QTest>
#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <utility>

#include "config_loader.h"
#include "core/place_texts.h"
#include "graphics/gui/icon.h"
#include "graphics/gui/pinimages.h"
#include "place_pins.h"
#include "runtime_paths.h"

/** The real item for the symbols of the GPU renderer, with a list instead of its controller */
static const char *const window_qml = R"(
import QtQuick
import NavitGUI
Window {
    width: 320; height: 320; visible: true; color: "#a0c0a0"
    function add(icon, size, x, y) { labels.append({
        labelX: x, labelY: y, labelText: "", labelIcon: icon, iconSize: size, textSize: 0, radius: 0,
        labelColor: "black", haloColor: "white", centered: false, labelOpacity: 1 }) }
    LabelOverlay { anchors.fill: parent; model: ListModel { id: labels; dynamicRoles: true } }
}
)";

class TestPlacePins : public QObject {
    Q_OBJECT

    static constexpr int icon_size = 22; /**< Of all layouts */
    QTemporaryDir m_dir;

    QString write(const QString &name, const QByteArray &content) const {
        const QString path = m_dir.filePath(name);
        QFile file(path);
        return file.open(QIODevice::WriteOnly) && file.write(content) == content.size() ? path : QString();
    }

    static QStringList layoutFiles() {
        QStringList ret;
        for (const QFileInfo &file : QDir(NAVIT_TEST_CONFIG_DIR).entryInfoList({"navit_layout_*.json"}))
            ret << file.filePath();
        return ret;
    }

    /** What has to be seen on another colour, 1 for no difference and 21 for black on white */
    static double contrast(const QColor &a, const QColor &b) {
        const auto light = [](const QColor &color) {
            const auto part = [](double value) {
                return value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
            };
            return 0.2126 * part(color.redF()) + 0.7152 * part(color.greenF()) + 0.0722 * part(color.blueF());
        };
        const double first = light(a), second = light(b);
        const auto [low, high] = std::minmax(first, second);
        return (high + 0.05) / (low + 0.05);
    }

    static PlacePin pin(const char *kind, Layout &layout) {
        const PlaceIcons &icons = PlaceIcons::instance();
        return icons.pin(ItemType::fromName(kind), icons.colors(layout)).value_or(PlacePin());
    }

    /** @return The largest difference of a colour where the pin isn't transparent, 255 if it isn't there */
    static int difference(const QImage &image, QPoint corner, const QImage &pin) {
        if (!image.rect().contains(QRect(corner, pin.size()))) return 255;
        int ret = 0;
        for (int y = 0; y < pin.height(); y++) {
            for (int x = 0; x < pin.width(); x++) {
                if (qAlpha(pin.pixel(x, y)) < 255) continue;
                const QRgb a = image.pixel(corner + QPoint(x, y)), b = pin.pixel(x, y);
                ret = std::max(
                    {ret, std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)), std::abs(qBlue(a) - qBlue(b))});
            }
        }
        return ret;
    }

   private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        NavitPaths::initEnvironment(QCoreApplication::applicationFilePath());
    }

    /** A kind of place that is added to a layout needs a picture, or a reason not to have one */
    void layoutsHavePictures() {
        QTest::failOnWarning();
        const PlaceIcons &icons = PlaceIcons::instance();
        QSet<QString> shown;
        QStringList missing;
        for (const QString &path : layoutFiles()) {
            Layout layout;
            QString error;
            QVERIFY2(ConfigLoader::loadLayout(path, layout, &error), qPrintable(error));
            QVERIFY2(layout.getPinColors().isEmpty(), qPrintable(path)); /* only for own layouts */
            for (LayoutLayer &layer : layout.getLayers()) {
                for (LayoutItemGraph &graph : layer.getItemgraphs()) {
                    for (const auto &element : graph.getElements()) {
                        if (element->getType() != LayoutElementType::Icon) continue;
                        auto &icon = static_cast<LayoutIcon &>(*element);
                        for (const item_type type : graph.getItemTypes()) {
                            if (!icon.isPin(type)) continue;
                            const QString kind = QString::fromLatin1(ItemType(type).name());
                            shown += kind;
                            const PlaceIcons::Icon *found = icons.find(kind);
                            if (found && found->picture.isEmpty()) missing << path.section('/', -1) + ' ' + kind;
                        }
                        /* Nothing else that is named may be missing. These are no places, and never had a file. */
                        const QString file = icon.getSrc();
                        if (file.isEmpty() || file.contains("%s") || file.startsWith("gui_")) continue;
                        const QString picture = NAVIT_TEST_ICONS_DIR "/" + file.section('.', 0, 0);
                        QVERIFY2(
                            QFile::exists(picture + ".svg") || QFile::exists(picture + ".png") ||
                                QFile::exists(NAVIT_TEST_ICONS_DIR "/" + file),
                            qPrintable(path + ' ' + file));
                    }
                }
            }
        }
        QVERIFY2(missing.isEmpty(), qPrintable(missing.join(", ")));
        QVERIFY2(shown.size() > 100, qPrintable(QString::number(shown.size())));
        for (const QString &kind : icons.withoutPicture()) {
            QVERIFY2(!icons.find(kind), qPrintable(kind + " has a picture"));
            QVERIFY2(ItemType::fromName(kind.toStdString()) != type_none, qPrintable(kind));
        }
    }

    /** A name alone doesn't tell whether it is a café or a bank */
    void namesComeWithTheirPins() {
        const PlaceIcons &icons = PlaceIcons::instance();
        int names = 0;
        for (const QString &path : layoutFiles()) {
            Layout layout;
            QVERIFY(ConfigLoader::loadLayout(path, layout));
            /* some layers have the same places as others that are switched off, nobody needs both of them */
            for (const bool active : {true, false}) {
                std::map<item_type, std::set<int>> symbols, texts;
                for (LayoutLayer &layer : layout.getLayers()) {
                    if (bool(layer.getActive()) != active) continue;
                    for (LayoutItemGraph &graph : layer.getItemgraphs()) {
                        bool has_symbol = false, has_text = false;
                        for (const auto &element : graph.getElements()) {
                            has_symbol |= element->getType() == LayoutElementType::Icon ||
                                          (element->getType() == LayoutElementType::Circle &&
                                           static_cast<LayoutCircle &>(*element).getRadius() > 0);
                            has_text |= element->getTextSize() > 0;
                        }
                        for (const item_type type : graph.getItemTypes()) {
                            if (!ItemType(type).isPoi() && type != type_highway_exit && type != type_town_ghost)
                                continue;
                            for (int order = graph.getOrder()->getMin();
                                 order <= std::min(graph.getOrder()->getMax(), 18); order++) {
                                if (has_symbol) symbols[type].insert(order);
                                if (has_text) texts[type].insert(order);
                            }
                        }
                    }
                }
                for (const auto &[type, orders] : texts) {
                    if (!icons.find(QString::fromLatin1(ItemType(type).name()))) continue;
                    names++;
                    QVERIFY2(
                        std::ranges::includes(symbols[type], orders),
                        qPrintable(path.section('/', -1) + ' ' + ItemType(type).name()));
                }
            }
        }
        QCOMPARE_GT(names, 300);
    }

    /** What drivers need is there early, and the small things only when there is space for them */
    void importantPlacesAppearFirst() {
        const PlaceIcons &icons = PlaceIcons::instance();
        for (const QString &path : layoutFiles()) {
            const QString name = path.section('/', -1);
            /* these only have a few places */
            if (name.contains("simple") || name.contains("_th.")) continue;
            Layout layout;
            QVERIFY(ConfigLoader::loadLayout(path, layout));
            std::map<QString, int> first;
            for (LayoutLayer &layer : layout.getLayers()) {
                for (LayoutItemGraph &graph : layer.getItemgraphs()) {
                    for (const auto &element : graph.getElements()) {
                        if (element->getType() != LayoutElementType::Icon) continue;
                        for (const item_type type : graph.getItemTypes()) {
                            const auto [found, is_new] = first.try_emplace(
                                QString::fromLatin1(ItemType(type).name()), graph.getOrder()->getMin());
                            if (!is_new) found->second = std::min(found->second, graph.getOrder()->getMin());
                        }
                    }
                }
            }
            for (const QString &kind : icons.kinds()) {
                if (kind == "*" || kind.contains('=') || kind.startsWith("poi_bicycle_")) continue;
                const QString what = name + ' ' + kind;
                const auto found = first.find(kind);
                QVERIFY2(found != first.end(), qPrintable(what + " isn't on the map"));
                const PlaceRank rank = icons.find(kind)->rank;
                if (rank == PlaceRank::Important) QVERIFY2(found->second <= 14, qPrintable(what));
                if (rank == PlaceRank::Minor) QVERIFY2(found->second >= 16, qPrintable(what));
            }
            /* many castles are also an attraction, this symbol tells less */
            QCOMPARE_LT(icons.rank(type_poi_castle), icons.rank(type_poi_attraction));
            QCOMPARE_LT(first["poi_castle"], first["poi_attraction"]);
            /* in the country there is hardly anything else, and these layouts have always shown more than the others */
            if (name.contains("_modern") || name.contains("_android")) continue;
            QVERIFY2(first["poi_car_parking"] <= 12 && first["poi_church"] <= 13, qPrintable(name));
        }
    }

    void tableNamesItsPictures() {
        QTest::failOnWarning();
        const PlaceIcons &icons = PlaceIcons::instance();
        Layout layout;
        const PinColors colors = icons.colors(layout);
        QSet<QString> used;
        for (const QString &kind : icons.kinds()) {
            const PlaceIcons::Icon *icon = icons.find(kind);
            QVERIFY(icon && !icon->picture.isEmpty());
            used += icon->picture;
            QVERIFY2(colors.contains(icon->group), qPrintable(kind));
        }
        QSet<QString> files;
        for (const QFileInfo &file : QDir(PlacePin::pictures).entryInfoList({"*.svg"})) files += file.baseName();
        QCOMPARE(used - files, QSet<QString>());
        QCOMPARE(files - used, QSet<QString>()); /* only what is needed is part of the program */

        const PlacePin empty{.color = Qt::blue, .ring = Qt::blue, .foreground = Qt::white};
        for (const QString &picture : used) {
            const QString path = QString("%1/%2.svg").arg(PlacePin::pictures, picture);
            QVERIFY2(QSvgRenderer(path).isValid(), qPrintable(path));
            PlacePin pin = empty;
            pin.picture = picture;
            for (const int pixels : {18, 24, 48}) {
                const QImage image = pin.draw(pixels);
                int seen = 0;
                for (int y = 0; y < pixels; y++) {
                    for (int x = 0; x < pixels; x++) {
                        if (image.pixelColor(x, y).red() < 128) continue;
                        seen++;
                        /* the ring is outside of that */
                        const double distance = std::hypot(x + 0.5 - pixels / 2., y + 0.5 - pixels / 2.);
                        QVERIFY2(distance < pixels / 2. / 1.13, qPrintable(picture));
                    }
                }
                /* neither lost nor only a spot */
                const double part = seen / (M_PI / 4 * pixels * pixels);
                QVERIFY2(part > 0.04 && part < 0.6, qPrintable(QString("%1 %2 %3").arg(picture).arg(pixels).arg(part)));
            }
        }
    }

    /** The search has the tags of OpenStreetMap and the map has its types, but the same place has to look the same */
    void tagsLookLikeTheMap() {
        static constexpr item_type types[] = {
#define ITEM2(x, y) type_##y,
#define ITEM(x) type_##x,
#include "item_def.h"
#undef ITEM2
#undef ITEM
        };
        const PlaceIcons &icons = PlaceIcons::instance();
        int count = 0;
        for (const item_type type : types) {
            const QString tag = tag_of_symbol(type);
            if (tag.isEmpty()) continue;
            count++;
            const QString kind = QString::fromLatin1(ItemType(type).name());
            const PlaceIcons::Icon *of_type = icons.find(kind), *of_tag = icons.find(tag);
            QVERIFY2(of_type && !of_type->picture.isEmpty(), qPrintable(kind + " has a name in lists, but no picture"));
            QCOMPARE(&icons.find(type, tag), of_type);
            QCOMPARE(&icons.find(type_none, tag), of_tag);
            /* the tag doesn't say which religion it is */
            if (tag == "amenity=place_of_worship") continue;
            QVERIFY2(of_type->picture == of_tag->picture && of_type->group == of_tag->group, qPrintable(tag));
        }
        QCOMPARE_GT(count, 90);

        /* the kinds that have a button */
        QFile file(NAVIT_TEST_ICONS_DIR "/../search/common.json");
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonArray categories = QJsonDocument::fromJson(file.readAll()).object()["categories"].toArray();
        QCOMPARE_GT(categories.size(), 30);
        const PlaceIcons::Icon *any = icons.find("=");
        for (const QJsonValue &category : categories) {
            for (const QJsonValue &tag : category["tags"].toArray()) {
                const PlaceIcons::Icon *icon = icons.find(tag.toString());
                QVERIFY2(icon != any && !icon->picture.isEmpty(), qPrintable(tag.toString()));
            }
            QStringList pictures;
            for (const QJsonValue &item : category["items"].toArray()) pictures += icons.find(item.toString())->picture;
            const QString picture = icons.find(category_tag(category["id"].toString()))->picture;
            QVERIFY2(pictures.isEmpty() || pictures.contains(picture), qPrintable(category["id"].toString() + picture));
        }
    }

    void everyPlaceHasAPicture() {
        const PlaceIcons &icons = PlaceIcons::instance();
        const PlaceIcons::Icon &any = icons.find(type_none, "");
        QVERIFY(!any.picture.isEmpty());
        for (const char *tag : {"amenity=igloo", "igloo=yes", "=", "igloo"})
            QCOMPARE(icons.find(type_none, tag).picture, any.picture);
        /* the class says something about it */
        QCOMPARE(icons.find(type_none, "shop=igloo").picture, icons.find("shop=*")->picture);
        QVERIFY(icons.find("shop=*")->picture != any.picture);
        QCOMPARE(icons.find("shop=*")->group, "shop");
        QVERIFY(icons.find("shop=bakery")->picture != icons.find("shop=*")->picture);
        /* the map only shows the name of this one, and doesn't know the other one at all */
        QVERIFY(!icons.find("poi_bend"));
        QCOMPARE(icons.find(type_poi_bend, "shop=bakery").picture, icons.find("shop=bakery")->picture);
        QCOMPARE(icons.find(type_poi_bend, "").picture, any.picture);
        QCOMPARE(icons.find(type_poi_custom0, "").picture, any.picture);
        /* a theme park is nothing to sleep in */
        QCOMPARE(icons.find("tourism=theme_park")->group, "culture");
        QCOMPARE(icons.find("leisure=resort")->group, "stay");
    }

    /** What isn't a place has a symbol of the interface. Each one that is named somewhere has to be there. */
    void interfaceHasItsSymbols() {
        QSet<QString> names;
        const auto read = [&](const QString &folder, const QStringList &filter, const QRegularExpression &expression) {
            for (const QFileInfo &info : QDir(NAVIT_TEST_ICONS_DIR + folder).entryInfoList(filter)) {
                QFile file(info.filePath());
                QVERIFY(file.open(QIODevice::ReadOnly));
                const QString text = QString::fromUtf8(file.readAll());
                for (auto i = expression.globalMatch(text); i.hasNext();) names += i.next().captured(1);
            }
        };
        const QRegularExpression files(R"(assets/([\w/-]+\.(?:svg|png)))");
        read("/../graphics/gui/NavitGUI", {"*.qml"}, files);
        read("/../graphics/gui", {"*.cpp"}, files);
        QCOMPARE_GT(names.size(), 30);
        const auto count = names.size();
        const QRegularExpression assets(R"((ionicons/[\w-]+))");
        QSet<QString> all = std::exchange(names, {});
        read("/../graphics/gui", {"*.cpp"}, assets);
        QCOMPARE_GT(names.size(), 5);
        for (const QString &name : std::as_const(names)) all += name + ".svg";
        QCOMPARE_GT(all.size(), count);
        for (const QString &name : std::as_const(all)) {
            const QString path = ":/NavitGUI/assets/" + name;
            QVERIFY2(QFile::exists(path), qPrintable(path));
            if (path.endsWith(".svg")) QVERIFY2(QSvgRenderer(path).isValid(), qPrintable(path));
        }
    }

    void picturesCanBeSeenByDayAndNight() {
        const PlaceIcons &icons = PlaceIcons::instance();
        Layout day, night;
        day.getColor() = Qt::white;
        night.getColor() = QColor(0x20, 0x20, 0x28);
        const PinColors by_day = icons.colors(day), by_night = icons.colors(night);
        QCOMPARE(
            QSet<QString>(by_day.keyBegin(), by_day.keyEnd()), QSet<QString>(by_night.keyBegin(), by_night.keyEnd()));
        for (auto i = by_day.begin(); i != by_day.end(); ++i) {
            if (i.key() == "ring" || i.key() == "picture") continue;
            const QColor dark = by_night[i.key()];
            QVERIFY2(contrast(i.value(), by_day["picture"]) > 3, qPrintable(i.key()));
            QVERIFY2(contrast(dark, by_night["picture"]) > 3, qPrintable(i.key()));
            QVERIFY2(dark.lightnessF() < i.value().lightnessF(), qPrintable(i.key()));
        }
        QVERIFY(pin("poi_cafe", day).image(24) != pin("poi_cafe", night).image(24));
    }

    /** A layout can have other colours, the ones that it doesn't name stay as they are */
    void layoutChangesColors() {
        const QJsonObject colors{{"food", "#112233"}, {"ring", "#445566"}}, bad{{"food", "orange juice"}};
        const auto layout_of = [&](const QJsonObject &pins) {
            const QJsonObject layout{{"name", "a"}, {"color", "#ffffff"}, {"pin_colors", pins}};
            return write("own.json", QJsonDocument(layout).toJson());
        };
        Layout usual, own;
        QString error;
        QVERIFY2(ConfigLoader::loadLayout(layout_of(colors), own, &error), qPrintable(error));
        const PlacePin before = pin("poi_cafe", usual), after = pin("poi_cafe", own);
        QCOMPARE(after.color, QColor(0x11, 0x22, 0x33));
        QCOMPARE(after.ring, QColor(0x44, 0x55, 0x66));
        QCOMPARE(after.foreground, before.foreground);
        QCOMPARE(pin("poi_hospital", own).color, pin("poi_hospital", usual).color);
        QVERIFY(!ConfigLoader::loadLayout(layout_of(bad), own, &error));
        QVERIFY(!error.isEmpty());
    }

    void sizes() {
        QCOMPARE(PlacePin::size(icon_size, false), 24);
        QCOMPARE(PlacePin::size(icon_size, true), 18);
        for (int size = 1; size < 100; size++) {
            QCOMPARE(PlacePin::size(size, false) % 2, 0);
            QCOMPARE_GE(PlacePin::size(size, false), PlacePin::size(size, true));
        }
        /* nobody can use up the memory with them */
        QVERIFY(PlacePin{}.image(1 << 30).width() < 5000);
        QCOMPARE(PlacePin{}.image(-1).width(), 1);
    }

    void addresses() {
        Layout layout;
        for (const char *kind : {"poi_cafe", "traffic_signals"}) {
            const PlacePin expected = pin(kind, layout);
            const QString prefix = QString("image://%1/").arg(PlacePin::image_provider);
            QVERIFY(expected.url().startsWith(prefix));
            QCOMPARE(QUrl(expected.url()).toString(), expected.url());
            const std::optional<PlacePin> found = PlacePin::fromId(expected.url().mid(prefix.size()));
            QVERIFY(found);
            QVERIFY(*found == expected);
        }
        for (const char *id :
             {"", "cafe", "../../cafe-ff000000-ff000000-ff000000-", "cafe-ff000000-ff000000--", "cafe-x-y-z-small",
              "cafe-ff000000-ff000000-ff000000--x"})
            QVERIFY2(!PlacePin::fromId(id), id);
        PinImages images;
        QSize size;
        QVERIFY(images.requestImage("nothing", &size, {24, 24}).isNull());
    }

    void damagedTable_data() {
        QTest::addColumn<QByteArray>("json");
        QTest::addColumn<QString>("warning");
        QTest::addColumn<bool>("other"); /**< Whether the other kinds still have their pictures */
        const auto row = [](const char *name, const QByteArray &json, const char *warning, bool other) {
            QTest::newRow(name) << json << warning << other;
        };
        row("no file", {}, ".*", false);
        row("no JSON", "{\"kinds\": {", "at character", false);
        row("a list", "[1, 2]", "it is empty", false);
        row("a wrong type", R"({"kinds": 5, "colors": [], "without_picture": {}})", "", false);
        const QByteArray other = R"("poi_bar": {"picture": "cup_with_saucer", "group": "public"})";
        row("no picture", R"({"kinds": {"poi_cafe": {"group": "public"}, )" + other + "}}", "poi_cafe", true);
        row("a path", R"({"kinds": {"poi_cafe": {"picture": "../a", "group": "public"}, )" + other + "}}", "poi_cafe",
            true);
        row("text instead of an object", R"({"kinds": {"poi_cafe": "cup", )" + other + "}}", "poi_cafe", true);
        row("the same as nothing", R"({"kinds": {"poi_cafe": "poi_bistro", )" + other + "}}", "poi_cafe", true);
        row("the same as itself",
            R"({"kinds": {"poi_cafe": "shop=tea", )" + other + R"(}, "tags": {"shop=tea": "poi_cafe"}})", "poi_cafe",
            true);
        row("a tag as a type", R"({"kinds": {"shop=tea": {"picture": "a", "group": "public"}, )" + other + "}}",
            "shop=tea", true);
        row("unknown kind", R"({"kinds": {"poi_unheard_of": {"picture": "a", "group": "public"}, )" + other + "}}",
            "poi_unheard_of", true);
        row("unknown rank",
            R"({"kinds": {"poi_cafe": {"picture": "../a", "group": "public", "rank": 1}, "poi_pub":
            {"picture": "a", "group": "public", "rank": "first"}, )" +
                other + "}}",
            "poi_pub", true);
        row("no color", R"({"colors": {"day": {"public": "x"}}, "kinds": {)" + other + "}}", "public", true);
    }
    /** There is a warning, and a pin without a picture */
    void damagedTable() {
        QFETCH(QByteArray, json);
        QFETCH(QString, warning);
        QFETCH(bool, other);
        const QString path = json.isEmpty() ? m_dir.filePath("nowhere.json") : write("table.json", json);
        if (!warning.isEmpty())
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression("some pins for the map can't be used, .*" + warning));
        const PlaceIcons icons = PlaceIcons::load(path);
        Layout layout;
        const PinColors colors = icons.colors(layout);
        const std::optional<PlacePin> cafe = icons.pin(type_poi_cafe, colors), bar = icons.pin(type_poi_bar, colors);
        QVERIFY(cafe && bar);
        QVERIFY(cafe->picture.isEmpty());
        QCOMPARE(bar->picture.isEmpty(), !other);
        for (const PlacePin &pin : {*cafe, *bar}) {
            QVERIFY(pin.color.isValid() && pin.ring.isValid() && pin.foreground.isValid());
            QVERIFY(PlacePin::fromId(pin.url().section('/', 3)));
        }
        QCOMPARE(cafe->image(24).pixelColor(12, 12), cafe->color);
    }

    void damagedPicture_data() {
        QTest::addColumn<QByteArray>("svg");
        QTest::newRow("no file") << QByteArray();
        QTest::newRow("empty") << QByteArray(" ");
        QTest::newRow("cut off") << QByteArray("<svg viewBox=\"0 0 15 15\"><pa");
        QTest::newRow("no picture") << QByteArray("\x89PNG\r\n and so on");
    }
    void damagedPicture() {
        QFETCH(QByteArray, svg);
        const PlacePin pin{
            .picture = svg.isEmpty() ? "none" : "damaged",
            .color = Qt::red,
            .ring = Qt::white,
            .foreground = Qt::white};
        if (!svg.isEmpty()) QVERIFY(!write("damaged.svg", svg).isEmpty());
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("the picture .* can't be used"));
        PlacePin neutral = pin;
        neutral.picture.clear();
        QCOMPARE(pin.draw(24, m_dir.path()), neutral.draw(24));
        QCOMPARE(neutral.draw(24).pixelColor(12, 12), QColor(Qt::red));
    }

    /**
     * The item of the GPU renderer shows them with every pixel of the screen, wherever they are. This test also runs
     * with screens that have 1.2 x 1.2 and 2 x 2 pixels for one. An own layout still has its files.
     *
     * It needs graphics hardware to find an image that is a bit beside the pixels. The software of Qt Quick, which is
     * used without a screen, moves all images to whole pixels.
     */
    void symbolsOnTheMap() {
        QQmlApplicationEngine engine;
        PinImages::addTo(engine);
        for (const QString &path : NavitPaths::qmlImportPaths()) engine.addImportPath(path);
        engine.loadData(window_qml);
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
        QVERIFY(window);
        const double ratio = window->effectiveDevicePixelRatio();
        qInfo() << ratio << "pixels," << window->rendererInterface()->graphicsApi();
        struct Shown {
            QString source;
            QPointF middle;
            QImage expected;
        };
        QList<Shown> all;
        const auto add = [&](const QString &source, int size, const QImage &expected) {
            for (int i = 0; i < 6; i++) {
                const QPointF middle(30.2 + 41.3 * i, 24.4 + 41 * (all.size() / 6) + i);
                QVERIFY(QMetaObject::invokeMethod(
                    window, "add", QVariant(source), QVariant(size), QVariant(middle.x()), QVariant(middle.y())));
                all.append({source, middle, expected});
            }
        };
        Layout day, night;
        night.getColor() = Qt::black;
        for (Layout *layout : {&day, &night}) {
            for (const char *kind : {"poi_cafe", "traffic_signals", "poi_hospital"}) {
                const PlacePin expected = pin(kind, *layout);
                const int size = expected.size(icon_size);
                QCOMPARE(size, expected.is_small ? 18 : 24);
                add(expected.url(), size, expected.image(qRound(size * ratio)));
            }
        }
        QImage own(icon_size, icon_size, QImage::Format_ARGB32_Premultiplied);
        own.fill(Qt::magenta);
        const QString file = m_dir.filePath("own.png");
        QVERIFY(own.save(file));
        QImage middle(4, 4, own.format());
        middle.fill(Qt::magenta);
        add(QUrl::fromLocalFile(file).toString(), icon_size, middle);

        /* Exactly the images, not more than a pixel of the screen beside their places. A picture of the window can take
         * a second, so QTRY_VERIFY would need minutes to find out that something is wrong. */
        QStringList wrong;
        const auto is_right = [&] {
            const QImage image = window->grabWindow();
            wrong.clear();
            for (const Shown &shown : all) {
                const QSizeF size = shown.expected.deviceIndependentSize() / ratio;
                const QPoint corner = ((shown.middle - QPointF(size.width(), size.height()) / 2) * ratio).toPoint();
                int best = 255;
                for (int y = -1; y <= 1; y++) {
                    for (int x = -1; x <= 1; x++)
                        best = std::min(best, difference(image, corner + QPoint(x, y), shown.expected));
                }
                /* the hardware rounds the colours */
                if (best > 2) wrong << QString("%1 at %2: %3").arg(shown.source).arg(shown.middle.x()).arg(best);
            }
            return wrong.isEmpty();
        };
        QVERIFY2(QTest::qWaitFor(is_right), qPrintable(wrong.join('\n')));
    }

    /** The lists of places have the same ones, in the size that they have there */
    void symbolsInTheLists() {
        Layout layout;
        const PlacePin expected = pin("poi_church", layout);
        Icon icon;
        icon.setSource(QUrl(expected.url()));
        icon.setSize({24, 20});
        for (const double ratio : {1., 1.25, 1.5, 2.}) {
            QImage image((QSizeF(24, 20) * ratio).toSize(), QImage::Format_ARGB32_Premultiplied);
            image.setDevicePixelRatio(ratio);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            icon.paint(&painter);
            painter.end();
            image.setDevicePixelRatio(1);
            const int pixels = qRound(20 * ratio);
            QCOMPARE(image.copy((image.width() - pixels) / 2, 0, pixels, pixels), expected.image(pixels));
            QCOMPARE(qAlpha(image.pixel(0, image.height() / 2)), 0);
        }
        /* a file is still possible after it, and an address that isn't one of a pin is reported */
        icon.setSource(QUrl::fromLocalFile(NAVIT_TEST_ICONS_DIR "/nav_destination_bk.svg"));
        QImage image(24, 20, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        const QImage empty = image;
        const auto paint = [&] {
            image.fill(Qt::transparent);
            QPainter painter(&image);
            icon.paint(&painter);
        };
        paint();
        QVERIFY(image != empty);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Can't read the icon"));
        icon.setSource(QUrl("image://pins/church"));
        paint();
        QCOMPARE(image, empty);
    }

    /** One picture with all of them and their names, if NAVIT_TEST_SCREENSHOTS is set */
    void sheet() {
        const QString folder = qEnvironmentVariable("NAVIT_TEST_SCREENSHOTS");
        if (folder.isEmpty()) QSKIP("NAVIT_TEST_SCREENSHOTS isn't set");
        QVERIFY(QDir().mkpath(folder));
        const PlaceIcons &icons = PlaceIcons::instance();
        QStringList kinds = icons.kinds();
        std::ranges::sort(kinds, {}, [&](const QString &kind) {
            const PlaceIcons::Icon *icon = icons.find(kind);
            return std::tuple(icon->group, icon->is_small, kind);
        });
        Layout day, night;
        night.getColor() = Qt::black;
        constexpr int columns = 6, row_height = 34, width = 270, ratio = 2;
        const int rows = static_cast<int>((kinds.size() + columns - 1) / columns);
        QImage image(QSize(columns * width, rows * row_height) * ratio, QImage::Format_RGB32);
        image.setDevicePixelRatio(ratio);
        image.fill(QColor(0xf2, 0xf1, 0xec));
        QPainter painter(&image);
        QFont font = painter.font();
        font.setPixelSize(13);
        painter.setFont(font);
        for (int i = 0; i < kinds.size(); i++) {
            const QPoint corner(i / rows * width, i % rows * row_height);
            int x = corner.x() + 4;
            for (Layout *layout : {&day, &night}) {
                if (layout == &night) painter.fillRect(x, corner.y(), 32, row_height, QColor(0x2a, 0x2f, 0x38));
                const PlacePin pin = PlaceIcons::pin(*icons.find(kinds[i]), icons.colors(*layout));
                const int size = pin.size(icon_size);
                QImage picture = pin.image(size * ratio);
                picture.setDevicePixelRatio(ratio);
                painter.drawImage(x + 16 - size / 2, corner.y() + (row_height - size) / 2, picture);
                x += 32;
            }
            painter.setPen(Qt::black);
            painter.drawText(
                QRect(x + 6, corner.y(), width - 76, row_height), Qt::AlignVCenter,
                QString(kinds[i]).remove(QRegularExpression("^(poi|tec)_")).replace('_', ' '));
        }
        painter.end();
        QVERIFY(image.save(QDir(folder).filePath("all-pins.png")));
    }
};

QTEST_MAIN(TestPlacePins)
#include "testPlacePins.moc"
