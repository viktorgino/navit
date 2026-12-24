#include <QElapsedTimer>
#include <QRandomGenerator>
#include <QTest>

#include <cmath>

#include "map/package/house_list.h"
#include "search_file.h"

using House = PlaceIndex::House;

class TestHouseList : public QObject {
    Q_OBJECT

    /* millionths of a degree */
    static constexpr qint64 lat = 51'480'007, lng = -3'180'007;

    static std::optional<std::vector<House>> read(
        const QByteArray &data, const QString &postcodes = "CF10 1EP|CF10 2AB") {
        const std::span bytes(reinterpret_cast<const unsigned char *>(data.constData()), std::size_t(data.size()));
        return HouseList{.street = 21, .lat = lat, .lng = lng, .postcodes = postcodes, .data = bytes}.read();
    }

   private slots:
    void housesOfAStreet() {
        const QByteArray data = HouseListWriter(lat, lng)
                                    .add("2", 51'480'100, -3'180'000, 1)
                                    .add("2b", 51'480'120, -3'180'500, 2)
                                    .add("4", 51'480'130, -3'181'000, 0, true)
                                    .add("300", 51'470'000, -3'179'990, 2)
                                    .add("Tŷ Gwyn;Flat 1", 51'480'000, 3'180'000)
                                    .data;
        const auto houses = read(data);
        QVERIFY(houses);
        const std::vector<House> expected = {
            {21, "2", {51.4801, -3.18}, "CF10 1EP"},   {21, "2b", {51.48012, -3.1805}, "CF10 2AB"},
            {21, "4", {51.48013, -3.181}, "", true},   {21, "300", {51.47, -3.17999}, "CF10 2AB"},
            {21, "Tŷ Gwyn;Flat 1", {51.48, 3.18}, ""},
        };
        QCOMPARE(houses->size(), expected.size());
        for (std::size_t i = 0; i < expected.size(); i++) {
            const House &house = (*houses)[i];
            QCOMPARE(house.number, expected[i].number);
            QCOMPARE(house.street, expected[i].street);
            QCOMPARE(house.postcode, expected[i].postcode);
            QCOMPARE(house.estimated, expected[i].estimated);
            QVERIFY(std::abs(house.position.lat - expected[i].position.lat) < 1e-9);
            QVERIFY(std::abs(house.position.lng - expected[i].position.lng) < 1e-9);
        }
    }

    /** The bytes of a list in the index of Wales, so that both sides can't have the same mistake */
    void realList() {
        const QByteArray data = QByteArray::fromHex("0144191D01"); /* number 17 */
        const auto houses = read(data, "SA18 3QJ");
        QVERIFY(houses);
        QCOMPARE(houses->size(), 1u);
        QCOMPARE(houses->front().number, "17");
        QCOMPARE(houses->front().postcode, "SA18 3QJ");
        /* the position of the street rounded down, 13 steps to the south and 15 to the west */
        QCOMPARE(std::llround(houses->front().position.lat * 1e5), 5'148'000 - 13);
        QCOMPARE(std::llround(houses->front().position.lng * 1e5), -318'001 - 15);
    }

    void emptyList() {
        const auto houses = read(QByteArray(1, 1));
        QVERIFY(houses);
        QVERIFY(houses->empty());
    }

    void damagedList_data() {
        QTest::addColumn<QByteArray>("data");
        const auto writer = [] { return HouseListWriter(lat, lng); };
        const auto entry = [](std::initializer_list<int> bytes) {
            QByteArray ret(1, 1);
            for (const int byte : bytes) ret += static_cast<char>(byte);
            return ret;
        };
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("other version") << QByteArray(1, 2);
        QTest::newRow("postcode that isn't there") << writer().add("1", lat, lng, 3).data;
        QTest::newRow("huge number for a postcode") << writer().add("1", lat, lng, 0xffffffff).data;
        QTest::newRow("beyond the pole") << writer().add("1", 90'000'010, lng).data;
        QTest::newRow("beyond 180 degrees") << writer().add("1", lat, -180'000'010).data;
        QTest::newRow("back from beyond the pole") << writer().add("1", 90'000'010, lng).add("2", lat, lng).data;
        QTest::newRow("no letter") << entry({4 + 1, '-', 0, 0, 0});
        QTest::newRow("text without a character") << entry({3, 0, 0, 0, 0});
        QTest::newRow("text and a number") << entry({4 + 3, 1, 'a', 0, 0, 0});
        QTest::newRow("text that is too long") << entry({3, 200, 'a', 0, 0, 0});
        QTest::newRow("number without an end") << entry({0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0, 0, 0});
        QTest::newRow("number with 35 bits") << entry({0xff, 0xff, 0xff, 0xff, 0x7f, 0, 0, 0});
        QByteArray far = entry({});
        for (int i = 0; i < 3; i++) far += entry({0xfc, 0xff, 0xff, 0xff, 0x0f, 0, 0, 0}).mid(1);
        QTest::newRow("house number that is too large") << far;
    }
    void damagedList() {
        QFETCH(QByteArray, data);
        QVERIFY(!read(data));
    }

    void cutList() {
        HouseListWriter writer(lat, lng);
        QList<qsizetype> ends{1};
        for (const char *number : {"1", "20a", "30", "a very long name", "4000"}) {
            writer.add(number, lat + 5000, lng - 5000, 1);
            ends += writer.data.size();
        }
        for (qsizetype size = 0; size <= writer.data.size(); size++) {
            const auto houses = read(writer.data.left(size));
            QCOMPARE(houses.has_value(), ends.contains(size));
            if (houses) QCOMPARE(qsizetype(houses->size()), ends.indexOf(size));
        }
    }

    /** A text can have been cut in the middle of a character. That is no reason to lose the street. */
    void brokenText() {
        const auto houses = read(HouseListWriter(lat, lng).add("Caf\xc3", lat, lng).add("\xff\xfe", lat, lng).data);
        QVERIFY(houses);
        QCOMPARE(houses->size(), 2u);
        QVERIFY(houses->front().number.startsWith("Caf"));
    }

    void limits() {
        HouseListWriter writer(lat, lng);
        for (int i = 0; i < HouseList::max_houses; i++) writer.add(QByteArray::number(i), lat + i, lng);
        const auto houses = read(writer.data);
        QVERIFY(houses);
        QCOMPARE(houses->size(), std::size_t(HouseList::max_houses));
        QCOMPARE(houses->back().number, "49999");
        QVERIFY(!read(writer.add("50000", lat, lng).data));

        const QByteArray one = HouseListWriter(lat, lng).add("1", lat, lng, 1).data;
        QVERIFY(read(one, QString(HouseList::max_houses - 1, u'|')));
        QVERIFY(!read(one, QString(HouseList::max_houses, u'|')));
    }

    /**
     * Whatever is in the list, only valid houses come out. NAVIT_TEST_FUZZ_SECONDS and NAVIT_TEST_FUZZ_SEED are the
     * ones of testPmtiles.cpp.
     */
    void randomDamage() {
        QRandomGenerator random(static_cast<quint32>(qEnvironmentVariableIntValue("NAVIT_TEST_FUZZ_SEED") + 1));
        const int seconds = qEnvironmentVariableIntValue("NAVIT_TEST_FUZZ_SECONDS");
        QElapsedTimer timer;
        timer.start();
        int count = 0, readable = 0;
        while (count < 20000 || timer.elapsed() < 1000 * seconds) {
            HouseListWriter writer(lat, lng);
            for (int i = random.bounded(30); i > 0; i--)
                writer.add(i % 5 ? "7" : "Flat", lat + random.bounded(5000), lng - random.bounded(5000), i % 3);
            QByteArray data = writer.data;
            if (count % 4 == 0) {
                /* no list at all */
                data.resize(random.bounded(1, 200));
                for (char &byte : data) byte = static_cast<char>(random.bounded(256));
                data[0] = 1;
            }
            for (int i = random.bounded(4); i > 0; i--)
                data[random.bounded(data.size())] = static_cast<char>(random.bounded(256));
            count++;
            const auto houses = read(data);
            if (!houses) continue;
            readable++;
            QVERIFY(houses->size() <= std::size_t(data.size()) / 4);
            for (const House &house : *houses) {
                QVERIFY(!house.number.isEmpty());
                QVERIFY(std::abs(house.position.lat) <= 90 && std::abs(house.position.lng) <= 180);
                QVERIFY(QStringList({"", "CF10 1EP", "CF10 2AB"}).contains(house.postcode));
            }
        }
        /* otherwise it only shows that everything is refused */
        QVERIFY(readable > count / 10 && readable < count);
        qInfo("%d of %d lists could be read", readable, count);
    }
};

QTEST_GUILESS_MAIN(TestHouseList)
#include "testHouseList.moc"
