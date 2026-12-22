#pragma once

#include <QByteArray>
#include <QPointF>
#include <algorithm>
#include <cmath>
#include <vector>

#include "core/geo_coord.h"

/**
 * @brief A town for map_textfile, made of everything that the map can draw
 *
 * It is always the same one: streets that are not quite straight, buildings with different heights, a railway, a
 * river, woods and labels. It is about 1.5 km large, and densely built in the middle.
 */
class TownMap {
   public:
    static constexpr GeoCoord center{.lat = 51.5, .lng = 0};

    TownMap() {
        addArea();
        for (int i = -blocks; i <= blocks; i++) {
            addStreet(i, true);
            addStreet(i, false);
        }
        for (int x = -blocks; x < blocks; x++) {
            for (int y = -blocks; y < blocks; y++) addBlock(x, y);
        }
    }

    const QByteArray &data() const { return m_data; }

    /** Get a place that is given in meters to the east and north of the center */
    static GeoCoord place(QPointF meters) {
        constexpr double degree = 111195;
        return {.lat = center.lat + meters.y() / degree, .lng = center.lng + meters.x() / (degree * 0.6225)};
    }

    /** A place on the streets that are drawn as straight lines between these places. In numbers of blocks. */
    static QPointF crossing(int x, int y) {
        return {x * block_size + 14 * std::sin(y * 1.3 + x * 0.4), y * block_size + 14 * std::sin(x * 1.1 - y * 0.3)};
    }

    /** The way along some of the streets */
    static std::vector<GeoCoord> route() {
        std::vector<GeoCoord> ret;
        for (int y = -blocks; y <= 0; y++) ret.push_back(place(crossing(0, y)));
        for (int x = 1; x <= 3; x++) ret.push_back(place(crossing(x, 0)));
        for (int y = 1; y <= blocks; y++) ret.push_back(place(crossing(3, y)));
        return ret;
    }

   private:
    static constexpr int blocks = 6;
    static constexpr double block_size = 120;

    QByteArray m_data;
    unsigned m_random = 1;

    /** Always the same numbers, unlike the distributions of the standard library */
    double random(double from, double to) {
        m_random = m_random * 1103515245 + 12345;
        return from + (to - from) * ((m_random >> 16) & 0x7fff) / 0x8000;
    }

    void addItem(const QByteArray &type, const std::vector<QPointF> &points) {
        m_data += "type=" + type + '\n';
        for (const QPointF &point : points) {
            const GeoCoord geo = place(point);
            m_data += QByteArray::number(geo.lng, 'f', 7) + ' ' + QByteArray::number(geo.lat, 'f', 7) + '\n';
        }
    }

    void addArea() {
        addItem("poly_wood", {{-1500, 300}, {-900, 420}, {-700, 900}, {-1000, 1400}, {-1600, 1300}, {-1500, 300}});
        addItem("poly_park", {{250, -700}, {600, -650}, {580, -380}, {260, -400}, {250, -700}});
        addItem("poly_water", {{700, 500}, {900, 450}, {1100, 700}, {950, 950}, {720, 800}, {700, 500}});
        std::vector<QPointF> river, railway, motorway;
        for (int i = -20; i <= 20; i++) {
            river.emplace_back(i * 100, -900 + 90 * std::sin(i * 0.5));
            railway.emplace_back(i * 100, 60 * i + 40 * std::sin(i * 0.2));
            motorway.emplace_back(-1200 + 5 * i * std::cos(i * 0.1), i * 100);
        }
        addItem("water_river", river);
        addItem("rail", railway);
        addItem("highway_land label=\"M1\"", motorway);
        addItem("town_label_1e4 label=\"Testtown\"", {{40, 40}});
        addItem("poi_fuel label=\"Fuel\"", {{-200, 170}});
    }

    void addStreet(int number, bool to_north) {
        std::vector<QPointF> points;
        for (int i = -blocks; i <= blocks; i++) points.push_back(to_north ? crossing(number, i) : crossing(i, number));
        QByteArray type = number % 6 == 0 ? "street_3_city" : number % 3 == 0 ? "street_2_city" : "street_1_city";
        type += QByteArray(" label=\"") + (to_north ? "Avenue " : "Street ") + QByteArray::number(number) + '"';
        if (number % 4 == 1) type += " flags=1"; /* oneway */
        addItem(type, points);
    }

    void addBlock(int x, int y) {
        /* less of them further away from the middle */
        const int count = std::max(1, 6 - (std::abs(x) + std::abs(y)) / 3);
        const QPointF corner = crossing(x, y);
        for (int i = 0; i < count; i++) {
            const QPointF p = corner + QPointF(20 + 30 * (i % 3) + random(0, 4), 22 + 42 * (i / 3) + random(0, 4));
            const double w = random(14, 24), h = random(16, 32), turn = random(-3, 3);
            const QByteArray height = QByteArray::number(static_cast<int>(random(4, 40)));
            addItem(
                "poly_building height=" + height,
                {p, p + QPointF(w, turn), p + QPointF(w - turn, h), p + QPointF(w / 2, h), p + QPointF(w / 2, h / 2),
                 p + QPointF(-turn, h / 2), p});
        }
    }
};
