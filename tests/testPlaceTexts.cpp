#include <QCoreApplication>
#include <QTest>

#include "core/place_texts.h"
#include "core/search_words.h"
#include "core/translations.h"

using Kind = FoundPlace::Kind;

namespace {

/** @return `<name> | <second line>` */
QString shown(const FoundPlace &place) { return place_name(place) + QStringLiteral(" | ") + place_detail(place); }

}  // namespace

/** What the results of the search look like, in English and German */
class TestPlaceTexts : public QObject {
    Q_OBJECT

    static bool load(const char *language) {
        return Translations::load(QLatin1String(language), QStringLiteral(NAVIT_TEST_LOCALE_DIR));
    }

   private slots:
    void cleanup() { Translations::load(QStringLiteral("C")); }

    void results_data() {
        QTest::addColumn<FoundPlace>("place");
        QTest::addColumn<QString>("english");
        QTest::addColumn<QString>("german");
        QTest::addColumn<QString>("label");

        const auto pharmacy = [](const QString &name, const Address &address) {
            return FoundPlace{
                .kind = Kind::Poi,
                .tag = "amenity=pharmacy",
                .name = name,
                .address = address,
                .context = "Butetown, Cardiff"};
        };
        QTest::newRow("shop") << pharmacy("Boots", {.house_number = "8", .street = "Bute Street", .town = "Cardiff"})
                              << "Boots | Pharmacy · Bute Street 8, Butetown, Cardiff"
                              << "Boots | Apotheke · Bute Street 8, Butetown, Cardiff"
                              << "Boots, Bute Street 8, Cardiff";
        QTest::newRow("guessed street") << pharmacy(
                                               "Boots",
                                               {.street = "Bute Street", .town = "Cardiff", .near_street = true})
                                        << "Boots | Pharmacy · Near Bute Street, Butetown, Cardiff"
                                        << "Boots | Apotheke · Nahe Bute Street, Butetown, Cardiff"
                                        << "Boots, Near Bute Street, Cardiff";
        /* it isn't there twice */
        QTest::newRow("no name") << pharmacy({}, {}) << "Pharmacy | Butetown, Cardiff"
                                 << "Apotheke | Butetown, Cardiff" << "Pharmacy";
        QTest::newRow("nothing known") << FoundPlace{.kind = Kind::Poi, .tag = "man_made=surveillance"} << "Place | "
                                       << "Ort | " << "Place";
        QTest::newRow("unknown kind of shop") << FoundPlace{.kind = Kind::Poi, .tag = "shop=magic", .name = "Merlin"}
                                              << "Merlin | Shop" << "Merlin | Geschäft" << "Merlin";
        QTest::newRow("another name") << FoundPlace{.kind = Kind::Town,
                                                    .tag = "place=city",
                                                    .name = "Caerdydd",
                                                    .other_name = "Cardiff",
                                                    .context = "Wales"}
                                      << "Caerdydd | Cardiff · City · Wales" << "Caerdydd | Cardiff · Stadt · Wales"
                                      << "Caerdydd, Wales";

        QTest::newRow("town like its county") << FoundPlace{.kind = Kind::Town,
                                                            .tag = "place=city",
                                                            .name = "Abertawe",
                                                            .other_name = "Swansea",
                                                            .context = "Swansea"}
                                              << "Abertawe | Swansea · City" << "Abertawe | Swansea · Stadt"
                                              << "Abertawe, Swansea";
        FoundPlace street{
            .kind = Kind::Street,
            .name = "High Street",
            .address = {.street = "High Street", .district = "Castle", .town = "Cardiff"},
            .context = "Castle, Cardiff"};
        QTest::newRow("street") << street << "High Street | Castle, Cardiff" << "High Street | Castle, Cardiff"
                                << "High Street, Castle, Cardiff";
        street.missing_number = "47";
        QTest::newRow("missing number") << street << "High Street | No number 47 · Castle, Cardiff"
                                        << "High Street | Keine Nummer 47 · Castle, Cardiff"
                                        << "High Street, Castle, Cardiff";
        FoundPlace house = street;
        house.kind = Kind::House;
        house.missing_number.clear();
        house.address.house_number = "12a";
        QTest::newRow("house") << house << "High Street 12a | Castle, Cardiff" << "High Street 12a | Castle, Cardiff"
                               << "High Street 12a, Castle, Cardiff";
        house.approximate = true;
        QTest::newRow("estimated house") << house << "High Street 12a | Approximate · Castle, Cardiff"
                                         << "High Street 12a | Ungefähr · Castle, Cardiff"
                                         << "High Street 12a, Castle, Cardiff";
        QTest::newRow("part of a postcode")
            << FoundPlace{.kind = Kind::Postcode, .name = "CF10 1", .context = "Cardiff", .approximate = true}
            << "CF10 1 | Approximate · Cardiff" << "CF10 1 | Ungefähr · Cardiff" << "CF10 1, Cardiff";
        QTest::newRow("coordinates") << FoundPlace{.kind = Kind::Coordinates, .position = {51.4816, -3.1791}}
                                     << "Place at 51.48160, -3.17910 | " << "Ort bei 51.48160, -3.17910 | "
                                     << "51.48160, -3.17910";
        QTest::newRow("position of a link")
            << FoundPlace{.kind = Kind::Coordinates, .name = "Cardiff Castle", .position = {51.4816, -3.1791}}
            << "Cardiff Castle | 51.48160, -3.17910" << "Cardiff Castle | 51.48160, -3.17910" << "Cardiff Castle";
        QTest::newRow("route of a link")
            << FoundPlace{.kind = Kind::Coordinates, .name = "Castle", .position = {51.4816, -3.1791}, .from_route = true}
            << "Castle | Only the destination of the route · 51.48160, -3.17910"
            << "Castle | Nur das Ziel der Route · 51.48160, -3.17910" << "Castle";
        QTest::newRow("saved") << FoundPlace{.kind = Kind::Saved, .name = "Work, Ringallee 7, Alphastadt", .saved = 0}
                               << "Work | Ringallee 7, Alphastadt" << "Work | Ringallee 7, Alphastadt"
                               << "Work, Ringallee 7, Alphastadt";
        /* a name can look like the place of an argument */
        QTest::newRow("strange name") << pharmacy("<b>%1</b>\n%2", {.street = "%1 %2", .near_street = true})
                                      << "<b>%1</b> %2 | Pharmacy · Near %1 %2, Butetown, Cardiff"
                                      << "<b>%1</b> %2 | Apotheke · Nahe %1 %2, Butetown, Cardiff"
                                      << "<b>%1</b> %2, Near %1 %2";
    }
    void results() {
        QFETCH(FoundPlace, place);
        QTEST(shown(place), "english");
        QTEST(place_label(place), "label");
        QVERIFY(load("de"));
        QTEST(shown(place), "german");
    }

    void categories() {
        QCOMPARE(category_title({.ids = {"fuel"}, .place = "Tenby", .center = {}}), "Petrol stations near Tenby");
        QCOMPARE(category_title({.ids = {"fuel"}, .place = {}, .center = {}}), "Petrol stations nearby");
        QCOMPARE(
            category_title({.ids = {"fuel"}, .place = {}, .center = {}}, true), "Petrol stations near the map center");
        QCOMPARE(category_title({.ids = {"fuel"}, .place = "Tenby", .center = {}}, true), "Petrol stations near Tenby");
        QCOMPARE(
            category_title({.ids = {"fuel", "car_repair"}, .place = {}, .center = {}}),
            "Petrol stations / Car repairs nearby");
        QCOMPARE(category_title({.ids = {"fuel"}, .place = "%2\n%1", .center = {}}), "Petrol stations near %2 %1");
        /* somebody can add his own ones to the file */
        QCOMPARE(category_title({.ids = {"igloo", "fuel"}, .place = {}, .center = {}}), "Petrol stations nearby");
        QCOMPARE(category_title({.ids = {"igloo"}, .place = {}, .center = {}}), "");
        QCOMPARE(category_tag("igloo"), "");
        QVERIFY(load("de"));
        QCOMPARE(
            category_title({.ids = {"fuel"}, .place = "Tenby", .center = {}}), "Tankstellen in der Nähe von Tenby");
        QCOMPARE(category_title({.ids = {"fuel"}, .place = {}, .center = {}}), "Tankstellen in der Nähe");
        QCOMPARE(
            category_title({.ids = {"fuel"}, .place = {}, .center = {}}, true), "Tankstellen nahe der Kartenmitte");
    }

    /** The card of a symbol says what it is, also if no index knows it */
    void symbolsHaveKinds() {
        QStringList titles;
        for (unsigned type = type_town_label; type < type_town_label + 0x1000; type++) {
            const ItemType symbol(static_cast<item_type>(type));
            const QString tag = tag_of_symbol(symbol);
            if (!tag_of_type(symbol).isEmpty()) QCOMPARE(tag, tag_of_type(symbol));
            if (tag.isEmpty()) continue;
            titles << kind_title(tag);
            QVERIFY2(!titles.last().isEmpty(), qPrintable(tag));
        }
        QVERIFY(titles.size() > 90);
        QVERIFY(load("de"));
        for (const QString &title : titles) QVERIFY2(!Translations::find(title.toUtf8()).isEmpty(), qPrintable(title));
        load("C");
        QCOMPARE(kind_title(tag_of_symbol(type_poi_bus_stop)), "Bus stop");
        QCOMPARE(kind_title(tag_of_symbol(type_poi_church)), "Place of worship");
        /* nobody goes to one without a name, see TileMesher */
        for (const item_type type : {type_poi_bus_stop, type_poi_post_box, type_poi_bicycle_parking})
            QCOMPARE(tag_of_type(type), "");
        QCOMPARE(tag_of_symbol(type_poi_bench), "");
    }

    /** What packages have besides the kinds with a symbol of their own */
    void landmarksHaveKinds() {
        const std::array kinds = {
            std::pair{"highway=rest_area", "Rest area"}, std::pair{"highway=services", "Service area"},
            std::pair{"junction=yes", "Junction"},       std::pair{"man_made=bridge", "Bridge"},
            std::pair{"man_made=tunnel", "Tunnel"},      std::pair{"natural=cape", "Headland"},
            std::pair{"natural=water", "Lake"}};
        for (const auto &[tag, title] : kinds) QCOMPARE(kind_title(tag), title);
        QVERIFY(load("de"));
        for (const auto &[tag, title] : kinds) QVERIFY2(!Translations::find(title).isEmpty(), title);
    }

    /** Whoever adds a category to the search needs texts for it */
    void allCategoriesHaveTexts() {
        const SearchWords words = SearchWords::load({}, {}, QStringLiteral(NAVIT_TEST_CONFIG_DIR "/../search"));
        QVERIFY(words.categories.size() > 30);
        for (const SearchCategory &category : words.categories) {
            const QString title = category_title(category.id);
            QVERIFY2(!title.isEmpty(), qPrintable(category.id));
            QVERIFY2(category.tags.contains(category_tag(category.id)), qPrintable(category.id));
            QVERIFY(load("de"));
            QVERIFY2(!Translations::find(title.toUtf8()).isEmpty(), qPrintable(title));
            QCOMPARE(category_title(category.id), Translations::find(title.toUtf8()));
            load("C");
            for (const QString &tag : category.tags) {
                const QString kind = kind_title(tag);
                QVERIFY2(!kind.isEmpty(), qPrintable(tag));
                QVERIFY(load("de"));
                QVERIFY2(!Translations::find(kind.toUtf8()).isEmpty(), qPrintable(kind));
                load("C");
            }
        }
    }
};

QTEST_GUILESS_MAIN(TestPlaceTexts)
#include "testPlaceTexts.moc"
