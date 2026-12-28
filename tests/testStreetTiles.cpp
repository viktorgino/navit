#include <QFile>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

#include "street_tiles.h"
#include "tile_index.h"

/** The streets in the tiles of Valhalla, without the plugin. test_street_driver has the tests for what they are. */
class TestStreetTiles : public QObject {
    Q_OBJECT

    static constexpr StreetTiles::Area everywhere{-90, -180, 90, 180};

    /** A file that ends with the last tile, and where the memory of the program ends too: reading more is a crash */
    class LastPage {
       public:
        explicit LastPage(const QString &name) {
            QFile source(QStringLiteral(NAVIT_TEST_DATA_DIR "/routing/") + name);
            if (!source.open(QIODevice::ReadOnly)) return;
            m_original = source.readAll();
            const TileIndex index = read_tile_index(std::as_bytes(std::span(m_original)), std::nullopt);
            const RoutingTile &last = index.tiles.back();
            m_original.truncate(
                reinterpret_cast<const char *>(last.data.data() + last.data.size()) - m_original.constData());
            constexpr qsizetype page = 4096;
            const qsizetype front = (page - m_original.size() % page) % page;
            m_file.setFileName(m_dir.filePath("streets"));
            if (!m_file.open(QIODevice::ReadWrite)) return;
            m_file.write(QByteArray(front, '\0') + m_original);
            m_file.flush();
            /* nothing is written to the file */
            uchar *data = m_file.map(0, m_file.size(), QFileDevice::MapPrivateOption);
            if (data) m_data = {reinterpret_cast<char *>(data) + front, static_cast<std::size_t>(m_original.size())};
        }
        std::span<char> data() const { return m_data; }
        void restore() { std::memcpy(m_data.data(), m_original.constData(), m_data.size()); }

       private:
        QTemporaryDir m_dir;
        QFile m_file;
        QByteArray m_original;
        std::span<char> m_data;
    };

    /**
     * @brief Read all that there is
     * @return The number of streets, nothing if the file is refused
     */
    static std::optional<int> readEverything(std::span<const char> file) {
        const TileIndex index = read_tile_index(std::as_bytes(file), std::nullopt);
        if (index.error) return std::nullopt;
        std::optional<StreetTiles> tiles;
        try {
            tiles.emplace(index.tiles);
        } catch (const std::runtime_error &) {
            return std::nullopt;
        }
        int ret = 0;
        for (const std::optional<StreetTiles::Area> &area : {std::optional<StreetTiles::Area>(), {everywhere}}) {
            std::vector<std::uint64_t> streets;
            for (const StreetTiles::List &list : tiles->lists(area)) tiles->read(list, area, streets);
            for (const std::uint64_t number : streets) ret += readStreet(*tiles, number);
        }
        return ret;
    }

    static bool readStreet(const StreetTiles &tiles, std::uint64_t number) {
        const std::optional<TileStreet> street = tiles.find(number);
        std::vector<StreetTiles::Coordinate> line;
        if (!street || !StreetTiles::readLine(*street, line)) return false;
        for (const auto &[lat, lng] : line) {
            if (!(std::abs(lat) <= 90 && std::abs(lng) <= 180)) qFatal("A place that doesn't exist");
        }
        /* so that every byte of the texts is used */
        std::string buffer;
        const StreetTiles::Names names = tiles.names(*street, buffer);
        const std::string text = std::string(names.name) + std::string(names.numbers);
        if (text.find('\0') != std::string::npos) qFatal("A text without an end");
        StreetTiles::layer(*street);
        if (tiles.country(*street).size() > 2) qFatal("A country without an end");
        return true;
    }

    static std::vector<StreetTiles::Coordinate> lineOf(const StreetTiles &tiles, std::uint64_t street) {
        std::vector<StreetTiles::Coordinate> ret;
        StreetTiles::readLine(*tiles.find(street), ret);
        return ret;
    }

   private slots:
    void initTestCase() { QVERIFY(LastPage("town.tar").data().size() > 0); }

    /** Each street is there once, although it has an edge for each direction */
    void knowsTheStreetOfEachEdge_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<std::size_t>("count");
        QTest::newRow("town") << "town.tar" << std::size_t(107);
        QTest::newRow("streets") << "streets.tar" << std::size_t(16);
    }
    void knowsTheStreetOfEachEdge() {
        QFETCH(QString, name);
        const LastPage file(name);
        const TileIndex index = read_tile_index(std::as_bytes(file.data()), std::nullopt);
        const StreetTiles tiles(index.tiles);
        std::map<std::uint64_t, std::multiset<int>> directions;
        int other_tile = 0;
        for (const RoutingTile &tile : index.tiles) {
            for (std::uint64_t i = 0; i < 1000; i++) {
                const std::uint64_t edge = tile.id | i << 25;
                const std::optional<StreetTiles::Direction> found = tiles.streetOf(edge);
                if (!found) continue;
                directions[found->street].insert(found->direction);
                QCOMPARE(edge == found->street, found->direction == 1);
                QCOMPARE(tiles.find(edge).has_value(), found->direction == 1);
                other_tile += (found->street & 0x1ffffff) != tile.id;
            }
        }
        std::vector<std::uint64_t> all;
        for (const StreetTiles::List &list : tiles.lists(std::nullopt)) tiles.read(list, std::nullopt, all);
        QTEST(all.size(), "count");
        QCOMPARE(directions.size(), all.size());
        for (const std::uint64_t street : all) QCOMPARE(directions[street], (std::multiset<int>{-1, 1}));
        QVERIFY(other_tile > 0); /* a street goes over the border */

        for (const std::uint64_t wrong :
             {~std::uint64_t{0}, std::uint64_t{7}, std::uint64_t{index.tiles[0].id} | std::uint64_t{1} << 45}) {
            QVERIFY(!tiles.streetOf(wrong));
            QVERIFY(!tiles.find(wrong));
        }
    }

    /** The lists of the squares often have only one of the two edges, and it isn't always the one of the street */
    void findsAllStreetsOfAnArea() {
        const LastPage file("town.tar");
        const TileIndex index = read_tile_index(std::as_bytes(file.data()), std::nullopt);
        const StreetTiles tiles(index.tiles);
        std::vector<std::uint64_t> all;
        for (const StreetTiles::List &list : tiles.lists(std::nullopt)) tiles.read(list, std::nullopt, all);
        std::size_t longest = 0;
        for (const std::uint64_t street : all) {
            const auto line = lineOf(tiles, street);
            /* in the middle of its first part, so that no other street of the place is needed for it */
            const double lat = (line[0].first + line[1].first) / 2, lng = (line[0].second + line[1].second) / 2;
            const StreetTiles::Area area{lat, lng, lat, lng};
            std::vector<std::uint64_t> found;
            for (const StreetTiles::List &list : tiles.lists(area)) tiles.read(list, area, found);
            QVERIFY(std::ranges::find(found, street) != found.end());
            longest = std::max(longest, found.size());
        }
        QVERIFY(longest < all.size()); /* the ones that are far away are left out */
    }

    /** A slip road has only the number of a European road where nobody has entered its own one. These numbers aren't on
     * the signs of the United Kingdom and Ireland. */
    void knowsTheNumbersOnTheSigns() {
        const LastPage file("streets.tar");
        const std::span<char> data = file.data();
        const TileIndex index = read_tile_index(std::as_bytes(data), std::nullopt);
        const StreetTiles tiles(index.tiles);
        std::vector<std::uint64_t> all;
        for (const StreetTiles::List &list : tiles.lists(std::nullopt)) tiles.read(list, std::nullopt, all);
        const auto numbersOf = [&](std::uint64_t street) {
            std::string buffer;
            return std::string(tiles.names(*tiles.find(street), buffer).numbers);
        };
        const auto motorway = std::ranges::find(all, "M4", numbersOf);
        QVERIFY(motorway != all.end());
        /* these streets have no country, and all of them have their own number */
        const TileStreet street = *tiles.find(*motorway);
        QCOMPARE(tiles.country(street), "");
        char *country = nullptr;
        for (std::size_t i = 0; i + 1 < data.size() && !country; i++) {
            const char old[] = {std::exchange(data[i], 'G'), std::exchange(data[i + 1], 'B')};
            if (tiles.country(street) == "GB") country = &data[i];
            data[i] = old[0];
            data[i + 1] = old[1];
        }
        QVERIFY(country);
        constexpr std::string_view own("M4\0", 3);
        for (auto text = std::ranges::search(data, own); !text.empty(); text = std::ranges::search(data, own))
            text[0] = '\0';
        for (const auto &[name, numbers] : {std::pair("GB", ""), std::pair("IE", ""), std::pair("DE", "E 30")}) {
            std::memcpy(country, name, 2);
            QCOMPARE(tiles.country(street), name);
            QCOMPARE(numbersOf(*motorway), numbers);
        }
    }

    /**
     * What is wrong in a tile may only lead to missing streets or wrong names, but not to a crash. Its header was
     * checked by read_tile_index(), but not the numbers of its parts.
     */
    void survivesDamagedTiles_data() {
        QTest::addColumn<QString>("name");
        QTest::newRow("town") << "town.tar";
        QTest::newRow("streets") << "streets.tar";
    }
    void survivesDamagedTiles() {
        QFETCH(QString, name);
        LastPage file(name);
        const std::span<char> data = file.data();
        const std::optional<int> right = readEverything(data);
        QVERIFY(right && *right > 0);
        int refused = 0, less = 0, same = 0;
        const auto check = [&] {
            const std::optional<int> found = readEverything(data);
            (!found ? refused : *found < *right ? less : same)++;
        };
        /* the town is larger, but has the same parts */
        const std::vector<int> values = name == "town.tar" ? std::vector{0xff} : std::vector{0x00, 0x7f, 0x80, 0xff};
        for (std::size_t i = 0; i < data.size(); i++) {
            for (const int value : values) {
                const char old = std::exchange(data[i], static_cast<char>(value));
                if (old != data[i]) check();
                data[i] = old;
            }
        }
        QCOMPARE(readEverything(data), right);
        /* several at once, with the same numbers each time */
        QRandomGenerator random(7);
        for (int i = 0; i < 5000; i++) {
            for (int j = 0; j < 20; j++)
                data[random.bounded(static_cast<quint32>(data.size()))] = static_cast<char>(random.bounded(256));
            check();
            file.restore();
        }
        qInfo() << refused << "refused," << less << "with less streets," << same << "with all of them";
        QVERIFY(refused > 0 && less > 0 && same > 0);
    }
};

QTEST_GUILESS_MAIN(TestStreetTiles)
#include "testStreetTiles.moc"
