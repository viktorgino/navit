#include <QTest>

#include "map_fixture.h"

extern "C" {
#include "country.h"
#include "search.h"
#include "search_houseno_interpol.h"
}

/** Runs the searches of the C interface one after the other, like the GUI does */
class SearchRecorder {
   public:
    QList<QByteArray> lines;
    explicit SearchRecorder(struct mapset *mapset) : m_list(search_list_new(mapset)) {}
    ~SearchRecorder() { search_list_destroy(m_list); }

    void search(enum attr_type type, const char *text, int partial) {
        lines << QByteArray("# ") + attr_to_name(type) + (partial ? " partial '" : " exact '") + text + "'";
        QByteArray query = text;
        struct attr attr{};
        attr.type = type;
        attr.u.str = query.data();
        search_list_search(m_list, &attr, partial);
        while (struct search_list_result *result = search_list_get_result(m_list)) lines << describe(*result);
    }
    void select(enum attr_type type, int number) {
        search_list_select(m_list, type, 0, 0);
        QVERIFY(search_list_select(m_list, type, number, 1));
    }

   private:
    struct search_list *m_list;

    static QByteArray describe(const struct search_list_result &result) {
        QByteArray ret;
        const auto add = [&](const char *name, const char *text) {
            if (text) ret += QByteArray(ret.isEmpty() ? "" : " ") + name + "=" + text;
        };
        if (result.house_number)
            add("house", result.house_number->house_number);
        else if (result.street)
            add("street", result.street->name);
        else if (result.town) {
            add("town", result.town->common.town_name);
            add("district", result.town->common.district_name);
            add("postal", result.town->common.postal);
        }
        else {
            add("country", result.country->name);
            add("iso2", result.country->iso2);
            add("iso3", result.country->iso3);
            add("car", result.country->car);
        }
        if (result.c) ret += QString::asprintf(" %d,%d", result.c->x, result.c->y).toUtf8();
        return ret;
    }
};

class TestSearch : public QObject {
    Q_OBJECT

    MapFixture::MapPtr m_map;
    MapFixture::MapsetPtr m_mapset;

   private slots:
    void initTestCase() {
        QVERIFY(MapFixture::init());
        m_map = MapFixture::open("binfile", "search_test.bin");
        QVERIFY(m_map);
        m_mapset = MapFixture::mapset({m_map.get()});
    }
    void cleanupTestCase() {
        m_mapset.reset();
        m_map.reset();
    }

    void matchesGolden() {
        SearchRecorder recorder(m_mapset.get());
        for (const char *text : {"Ger", "ger", "united", "kingdom", "DE", "CH", "Aland", "nowhere"})
            recorder.search(attr_country_all, text, 1);
        recorder.search(attr_country_all, "Austria", 0);
        recorder.select(attr_country_all, 1);
        recorder.search(attr_town_or_district_name, "Alp", 1);
        recorder.search(attr_country_all, "Germany", 0);
        recorder.select(attr_country_all, 1);
        for (const char *text : {"Alp", "alphas", "ALT", "\xc3\xb6rt", "ort", "stadt", "x"})
            recorder.search(attr_town_or_district_name, text, 1);
        recorder.search(attr_town_or_district_name, "Alphastadt", 0);
        recorder.select(attr_town_or_district_name, 1);
        for (const char *text : {"H", "haupt", "hauptstrasse", "markt", "Dorf", "Ring"})
            recorder.search(attr_street_name, text, 1);
        recorder.search(attr_street_name, "Hafenweg", 0);
        recorder.select(attr_street_name, 1);
        recorder.search(attr_house_number, "", 1);
        recorder.search(attr_street_name, "Haupt", 1);
        recorder.select(attr_street_name, 1);
        for (const char *text : {"", "1", "12", "12B", "5", "99"}) recorder.search(attr_house_number, text, 1);
        recorder.search(attr_house_number, "1", 0);
        MapFixture::compareWithGolden(recorder.lines, "search_golden.txt");
    }
};

QTEST_GUILESS_MAIN(TestSearch)
#include "testSearch.moc"
