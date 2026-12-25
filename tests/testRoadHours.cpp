#include <QDateTime>
#include <QFile>
#include <QTest>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <valhalla/baldr/timedomain.h>

#include "road_clock.h"
#include "road_hours.h"
#include "route_engine.h"
#include "tile_index.h"

using valhalla::baldr::TimeDomain;

namespace {

/** What a clock shows, as if it was UTC */
std::int64_t at(const QString &time) { return QDateTime::fromString(time + 'Z', Qt::ISODate).toSecsSinceEpoch(); }

/** A clock that shows UTC */
RoadClock clock_at(const QString &time) { return {at(time), {{0, 0}}}; }

/** @param days Has one bit for each day, the first one is Sunday */
TimeDomain hours(int days, int from, int to) {
    TimeDomain ret;
    ret.set_dow(static_cast<std::uint8_t>(days));
    ret.set_begin_hrs(static_cast<std::uint8_t>(from / 100));
    ret.set_begin_mins(static_cast<std::uint8_t>(from % 100));
    ret.set_end_hrs(static_cast<std::uint8_t>(to / 100));
    ret.set_end_mins(static_cast<std::uint8_t>(to % 100));
    return ret;
}

TimeDomain season(int from_month, int from_day, int to_month, int to_day) {
    TimeDomain ret;
    ret.set_begin_month(static_cast<std::uint8_t>(from_month));
    ret.set_begin_day_dow(static_cast<std::uint8_t>(from_day));
    ret.set_end_month(static_cast<std::uint8_t>(to_month));
    ret.set_end_day_dow(static_cast<std::uint8_t>(to_day));
    return ret;
}

/* The rows of data/routing/hours.osm, it has a drawing of them */
enum Row { Permit, Market, School, Night, Winter, Bus, Turn, Shop, Fish, Mews };
RouteEngine::Coordinate place(Row row, double lng, double north = 0) { return {45 + 0.05 * int(row) + north, lng}; }
constexpr double west = -30.099, inside = -30.0785, east = -30.056;

}  // namespace

/** Roads that are closed at certain hours, without the plugin */
class TestRoadHours : public QObject {
    Q_OBJECT

    QByteArray m_data;
    TileIndex m_index;
    std::unique_ptr<RouteEngine> m_engine;

    static RouteEngine::Request request(RouteEngine::Coordinate from, RouteEngine::Coordinate to, RoadClock clock) {
        return {.places = {from, to}, .costing = "auto", .clock = std::move(clock)};
    }
    RouteEngine::Result calculate(const RouteEngine::Request &request) const {
        return m_engine->calculate(request, {});
    }
    /** The way over Ring Road is twice as long */
    static bool isDirect(const RouteEngine::Result &route) { return route.length < 5000; }
    static std::vector<RouteEngine::Closure> closures(const RouteEngine::Result &route) {
        std::vector<RouteEngine::Closure> ret;
        for (const RouteEngine::Edge &edge : route.edges) {
            if (edge.closure) ret.push_back(*edge.closure);
        }
        return ret;
    }

   private slots:
    void initTestCase() {
        QFile file(QStringLiteral(NAVIT_TEST_DATA_DIR "/routing/hours.tar"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        m_data = file.readAll();
        m_index = read_tile_index(std::as_bytes(std::span(m_data.constData(), m_data.size())), std::nullopt);
        QVERIFY(!m_index.error);
        m_engine = std::make_unique<RouteEngine>(m_index.tiles);
    }

    void knowsRules_data() {
        QTest::addColumn<quint64>("rule");
        QTest::addColumn<QString>("time");
        QTest::addColumn<bool>("holds");
        const auto row = [](const char *name, const TimeDomain &rule, const char *time, bool holds) {
            QTest::newRow(name) << quint64(rule.td_value()) << QString(time) << holds;
        };
        /* 2027-01-13 is a Wednesday */
        const TimeDomain day = hours(0, 700, 1900), night = hours(0, 1900, 700), all = hours(0, 0, 0);
        row("before", day, "2027-01-13T06:59:59", false);
        row("begin", day, "2027-01-13T07:00:00", true);
        row("last second", day, "2027-01-13T18:59:59", true);
        row("end", day, "2027-01-13T19:00:00", false);
        row("over midnight, evening", night, "2027-01-13T19:00:00", true);
        row("over midnight, morning", night, "2027-01-13T06:59:59", true);
        row("over midnight, day", night, "2027-01-13T07:00:00", false);
        row("whole day", all, "2027-01-13T00:00:00", true);
        row("until 24:00", hours(0, 1900, 2400), "2027-01-13T23:59:59", true);
        row("until 23:59", hours(0, 1900, 2359), "2027-01-13T23:59:59", true);
        row("until 24:00, next day", hours(0, 1900, 2400), "2027-01-14T00:00:00", false);

        const TimeDomain working = hours(62, 800, 900), sunday = hours(1, 0, 0), friday = hours(32, 2200, 500);
        row("Monday", working, "2027-01-11T08:30:00", true);
        row("Friday", working, "2027-01-15T08:30:00", true);
        row("Saturday", working, "2027-01-16T08:30:00", false);
        row("Sunday", working, "2027-01-17T08:30:00", false);
        row("whole Sunday", sunday, "2027-01-17T23:59:59", true);
        row("not Monday", sunday, "2027-01-18T00:00:00", false);
        row("Friday night", friday, "2027-01-15T22:00:00", true);
        row("Friday night, Saturday", friday, "2027-01-16T04:59:59", true);
        row("Thursday night, Friday", friday, "2027-01-15T04:00:00", false);
        row("Saturday night", friday, "2027-01-16T23:00:00", false);

        const TimeDomain winter = season(11, 0, 3, 0), summer = season(4, 15, 10, 15);
        row("winter begins", winter, "2027-11-01T00:00:00", true);
        row("winter, new year", winter, "2028-01-01T12:00:00", true);
        row("winter ends", winter, "2027-03-31T23:59:59", true);
        row("after winter", winter, "2027-04-01T00:00:00", false);
        row("summer begins", summer, "2027-04-15T00:00:00", true);
        row("before summer", summer, "2027-04-14T23:59:59", false);
        row("summer ends", summer, "2027-10-15T23:59:59", true);
        row("after summer", summer, "2027-10-16T00:00:00", false);

        /* like "Mar[-1] - Oct[-1]" with Sundays */
        TimeDomain weeks;
        weeks.set_type(true);
        weeks.set_begin_month(3);
        weeks.set_begin_day_dow(1);
        weeks.set_begin_week(5);
        weeks.set_end_month(10);
        weeks.set_end_day_dow(1);
        weeks.set_end_week(5);
        row("last Sunday in March", weeks, "2027-03-28T00:00:00", true);
        row("before it", weeks, "2027-03-27T12:00:00", false);
        row("last Sunday in October", weeks, "2027-10-31T12:00:00", true);
        row("after it", weeks, "2027-11-01T00:00:00", false);
    }
    void knowsRules() {
        QFETCH(quint64, rule);
        QFETCH(QString, time);
        QTEST(holds(TimeDomain(rule), at(time)), "holds");
    }

    void clockChanges() {
        const std::int64_t spring = at("2027-03-28T01:00:00"), autumn = at("2027-10-31T01:00:00");
        const RoadClock clock(spring - 3600, {{0, 0}, {spring, 3600}, {autumn, 0}});
        QCOMPARE(clock.local(spring - 1), at("2027-03-28T00:59:59"));
        QCOMPARE(clock.local(spring), at("2027-03-28T02:00:00"));
        QCOMPARE(clock.utc(at("2027-03-28T00:59:59")), spring - 1);
        QCOMPARE(clock.utc(at("2027-03-28T01:30:00")), spring); /* there is no such time */
        QCOMPARE(clock.utc(at("2027-03-28T02:30:00")), spring + 1800);
        QCOMPARE(clock.utc(at("2027-10-31T01:30:00")), autumn - 1800); /* it comes twice */
        QCOMPARE(clock.utc(at("2027-10-31T02:00:00")), autumn + 3600);
        QVERIFY(!RoadClock().isKnown());
    }

    void avoidsClosedRoads_data() {
        QTest::addColumn<int>("row");
        QTest::addColumn<QString>("departure"); /* the road is two minutes away */
        QTest::addColumn<bool>("direct");
        QTest::addColumn<bool>("through"); /* direct with Request::through */
        const auto row = [](Row row, const char *time, bool direct, bool through) {
            QTest::addRow("%d %s", row, time) << int(row) << QString(time) << direct << through;
        };
        row(Permit, "2027-01-13T00:30:00", true, true);
        row(Permit, "2027-01-13T06:55:00", true, true);
        row(Permit, "2027-01-13T06:58:30", false, true); /* it is still open now */
        row(Permit, "2027-01-13T12:00:00", false, true);
        row(Permit, "2027-01-13T18:50:00", false, true);
        row(Permit, "2027-01-13T19:00:00", true, true);
        row(Permit, "2027-01-13T18:59:30", true, true); /* it isn't open yet */
        row(Market, "2027-01-13T06:55:00", true, true);
        row(Market, "2027-01-17T12:00:00", false, true);
        row(Market, "2027-01-13T19:00:00", true, true);
        row(School, "2027-01-13T07:50:00", true, true);
        row(School, "2027-01-13T07:58:30", false, false);
        row(School, "2027-01-13T08:30:00", false, false);
        row(School, "2027-01-13T09:00:00", true, true);
        row(School, "2027-01-16T08:30:00", true, true);
        row(Night, "2027-01-15T02:00:00", true, true);
        row(Night, "2027-01-15T23:00:00", false, false);
        row(Night, "2027-01-15T23:59:00", false, false);
        row(Night, "2027-01-16T02:00:00", false, false);
        row(Night, "2027-01-17T02:00:00", false, false);
        row(Night, "2027-01-17T05:00:00", true, true);
        row(Night, "2027-01-18T02:00:00", true, true);
        row(Winter, "2027-03-31T12:00:00", false, false);
        row(Winter, "2027-04-01T12:00:00", true, true);
        row(Winter, "2027-10-31T12:00:00", true, true);
        row(Winter, "2027-10-31T23:59:00", false, false);
        row(Bus, "2027-01-13T12:00:00", false, false);
        row(Bus, "2027-01-13T20:00:00", false, false); /* the hours are for others */
        row(Turn, "2027-01-13T06:50:00", true, true);
        row(Turn, "2027-01-13T12:00:00", false, false);
        row(Turn, "2027-01-13T19:00:00", true, true);
        row(Shop, "2027-01-13T12:00:00", false, false);
        row(Shop, "2027-01-13T20:00:00", false, false); /* only for deliveries */
        row(Fish, "2027-01-13T12:00:00", false, false);
        row(Fish, "2027-01-13T20:00:00", false, false);
        row(Mews, "2027-01-13T12:00:00", false, false);
        row(Mews, "2027-01-13T20:00:00", false, false); /* the other half stays only for destinations */
    }
    void avoidsClosedRoads() {
        QFETCH(int, row);
        QFETCH(QString, departure);
        const auto from = place(Row(row), west), to = place(Row(row), east);
        RouteEngine::Request request = this->request(from, to, clock_at(departure));
        const RouteEngine::Result route = calculate(request);
        QCOMPARE(route.status, RouteEngine::Status::Done);
        QTEST(isDirect(route), "direct");
        for (const RouteEngine::Closure &closure : closures(route)) QVERIFY(!closure.active);

        request.through = true;
        const RouteEngine::Result through = calculate(request);
        QTEST(isDirect(through), "through");
        /* whoever asks for it only gets another route if it was announced */
        if (row != Mews) QCOMPARE(route.leftOut, isDirect(through) && !isDirect(route));
        if (row != Mews && route.leftOut) {
            const std::vector<RouteEngine::Closure> closed = closures(through);
            QCOMPARE(closed.size(), 2);
            for (const RouteEngine::Closure &closure : closed) {
                QVERIFY(closure.active);
                QCOMPARE(closure.from, at(departure.left(10) + "T07:00:00"));
                QCOMPARE(closure.to, at(departure.left(10) + "T19:00:00"));
            }
        }
    }

    /** Nobody can come from the west then, but from the other side */
    void knowsHoursOfTurns() {
        const RouteEngine::Result back =
            calculate(request(place(Turn, east), place(Turn, west), clock_at("2027-01-13T12:00:00")));
        QVERIFY(isDirect(back));
        QVERIFY(closures(back).empty());
    }

    void tellsTheNextHours() {
        const auto next = [&](Row row, const char *time) {
            const RouteEngine::Result route = calculate(request(place(row, west), place(row, east), clock_at(time)));
            const std::vector<RouteEngine::Closure> all = closures(route);
            return all.empty() ? std::optional<RouteEngine::Closure>() : all.front();
        };
        const auto school = next(School, "2027-01-13T07:00:00");
        QVERIFY(school && !school->active);
        QCOMPARE(school->from, at("2027-01-13T08:00:00"));
        QCOMPARE(school->to, at("2027-01-13T09:00:00"));
        /* over midnight */
        const auto permit = next(Permit, "2027-01-13T22:00:00");
        QVERIFY(permit && !permit->active);
        QCOMPARE(permit->from, at("2027-01-14T07:00:00"));
        /* on Monday, that is too far away */
        QVERIFY(!next(School, "2027-01-16T07:00:00"));
        /* months are too long to tell the end */
        const auto winter = next(Winter, "2027-10-31T12:00:00");
        QVERIFY(winter && !winter->active);
        QCOMPARE(winter->from, at("2027-11-01T00:00:00"));
        QVERIFY(!winter->to);
    }

    /** Who has a destination there can always use it. That isn't true for a place behind it, but there is no other way.
     */
    void reachesPlacesInside() {
        for (const Row row : {Permit, Market, School}) {
            for (const RoadClock &clock : {clock_at("2027-01-13T08:30:00"), RoadClock()}) {
                const RouteEngine::Result there = calculate(request(place(row, west), place(row, inside), clock));
                QCOMPARE(there.status, RouteEngine::Status::Done);
                QVERIFY(there.length < 2000);
                QVERIFY(closures(there).empty());
                const RouteEngine::Result back = calculate(request(place(row, inside), place(row, west), clock));
                QVERIFY(back.length < 2000);
                QVERIFY(closures(back).empty());
                /* only over the rest of the same road */
                const RouteEngine::Result on = calculate(request(place(row, inside), place(row, east), clock));
                QVERIFY(on.length < 2500);
                QVERIFY(closures(on).empty());
                const RouteEngine::Result over = calculate(request(place(row, east), place(row, inside), clock));
                QVERIFY(over.length < 2500);
                QVERIFY(closures(over).empty());

                const RouteEngine::Result yard =
                    calculate(request(place(row, west), place(row, -30.0775, -0.0015), clock));
                QCOMPARE(yard.status, RouteEngine::Status::Done);
                const std::vector<RouteEngine::Closure> closed = closures(yard);
                QCOMPARE(closed.size(), 1);
                QVERIFY(closed.front().active);
            }
        }
    }

    /** The search from the destination comes to the street first. Valhalla's label has the mark for destinations, also
     * while the street is open. */
    void usesOpenRoadsNearThePlaces_data() {
        QTest::addColumn<QString>("departure");
        QTest::addColumn<bool>("through");
        QTest::addRow("evening") << "2027-01-13T20:00:00" << false;
        QTest::addRow("night") << "2027-01-13T03:00:00" << false;
        QTest::addRow("before it is closed") << "2027-01-13T06:50:00" << false;
        QTest::addRow("somebody with a permit") << "2027-01-13T12:00:00" << true;
    }
    void usesOpenRoadsNearThePlaces() {
        QFETCH(QString, departure);
        QFETCH(bool, through);
        constexpr double before = -30.0805, behind = -30.0745;
        for (const Row row : {Permit, Market}) {
            const auto length = [&](double from, double to) {
                RouteEngine::Request request = this->request(place(row, from), place(row, to), clock_at(departure));
                request.through = through;
                return calculate(request).length;
            };
            QCOMPARE_LT(length(west, behind), 2500);
            QCOMPARE_LT(length(east, before), 2500);
            QCOMPARE_LT(length(before, east), 2500);
            QCOMPARE_LT(length(behind, west), 2500);
            for (const double middle : {inside, -30.0765}) {
                QCOMPARE_LT(length(west, middle), 2000);
                QCOMPARE_LT(length(east, middle), 2500);
                QCOMPARE_LT(length(middle, west), 2000);
                QCOMPARE_LT(length(middle, east), 2500);
            }
        }
    }

    /** Also if the hours begin or end during the trip, there is nothing to tell about it */
    void leavesPlacesInsideAlone() {
        const auto count = [&](Row row, const char *time, double from, double to) {
            return closures(calculate(request(place(row, from), place(row, to), clock_at(time)))).size();
        };
        for (const char *time : {"2027-01-13T06:50:00", "2027-01-13T06:58:00", "2027-01-13T18:58:30"}) {
            for (const Row row : {Permit, Market}) {
                QCOMPARE(count(row, time, west, inside), 0);
                QCOMPARE(count(row, time, east, inside), 0);
                QCOMPARE(count(row, time, inside, east), 0);
            }
        }
        QCOMPARE(count(School, "2027-01-13T07:50:00", east, inside), 0);
        /* the yard is behind it */
        const RouteEngine::Result yard =
            calculate(request(place(Permit, west), place(Permit, -30.0775, -0.0015), clock_at("2027-01-13T06:50:00")));
        QCOMPARE(closures(yard).size(), 1);
        QVERIFY(!closures(yard).front().active);
    }

    /** Pedestrians have these streets, but who has a destination there can drive to it */
    void reachesPlacesInPedestrianZones() {
        for (const char *time : {"2027-01-13T12:00:00", "2027-01-13T20:00:00"}) {
            for (const Row row : {Shop, Fish}) {
                const RouteEngine::Result there =
                    calculate(request(place(row, east), place(row, inside), clock_at(time)));
                QCOMPARE(there.status, RouteEngine::Status::Done);
                QCOMPARE_LT(there.length, 2500);
                QVERIFY(closures(there).empty());
            }
        }
    }

    /** A vehicle that is faster than expected must not come before that */
    void tellsWhenItIsOpened() {
        const auto first = [&](const char *time) {
            const auto all = closures(calculate(request(place(Permit, west), place(Permit, east), clock_at(time))));
            return all.empty() ? RouteEngine::Closure{true, {}, {}} : all.front();
        };
        const RouteEngine::Closure before = first("2027-01-13T18:59:30");
        QVERIFY(!before.active);
        QCOMPARE(before.opened, at("2027-01-13T19:00:00"));
        QCOMPARE(before.from, at("2027-01-14T07:00:00"));
        const RouteEngine::Closure after = first("2027-01-13T19:00:30");
        QVERIFY(!after.active && !after.opened);
    }

    /** Only the road that the driver has chosen */
    void acceptsRoads() {
        RouteEngine::Request request =
            this->request(place(Permit, west), place(Permit, east), clock_at("2027-01-13T12:00:00"));
        request.through = true;
        const RouteEngine::Result through = calculate(request);
        request.through = false;
        for (const RouteEngine::Edge &edge : through.edges) {
            if (edge.closure) request.accepted.push_back(edge.id);
        }
        QCOMPARE(request.accepted.size(), 2);
        QVERIFY(isDirect(calculate(request)));
        std::swap(request.places[0], request.places[1]);
        QVERIFY(isDirect(calculate(request)));
        request.accepted.pop_back();
        QVERIFY(!isDirect(calculate(request)));
        /* a closed road isn't opened by that */
        request.places = {place(School, west), place(School, east)};
        request.clock = clock_at("2027-01-13T07:00:00");
        for (const RouteEngine::Edge &edge : calculate(request).edges) request.accepted.push_back(edge.id);
        request.clock = clock_at("2027-01-13T08:30:00");
        QVERIFY(!isDirect(calculate(request)));
    }

    /** Each restriction counts then, and nobody tells hours */
    void worksWithoutClock() {
        for (const Row row : {Permit, Market, School, Night, Winter, Bus, Turn}) {
            RouteEngine::Request request = this->request(place(row, west), place(row, east), {});
            const RouteEngine::Result route = calculate(request);
            QCOMPARE(route.status, RouteEngine::Status::Done);
            QVERIFY(!isDirect(route));
            QVERIFY(closures(route).empty());
            request.through = true;
            const RouteEngine::Result through = calculate(request);
            QCOMPARE(isDirect(through), row == Permit || row == Market);
            for (const RouteEngine::Closure &closure : closures(through))
                QVERIFY(closure.active && !closure.from && !closure.to);
        }
    }

    /** The road is closed from 7:00 to 19:00 of the time that its clock shows */
    void knowsSummerTime() {
        const std::int64_t spring = at("2027-03-28T01:00:00");
        const auto route = [&](const char *utc) {
            const std::int64_t departure = at(utc);
            std::vector<RoadClock::Offset> offsets{{0, 0}, {spring, 3600}};
            return calculate(request(place(Permit, west), place(Permit, east), {departure, std::move(offsets)}));
        };
        QVERIFY(isDirect(route("2027-03-27T06:30:00")));
        QVERIFY(!isDirect(route("2027-03-27T18:30:00")));
        QVERIFY(!isDirect(route("2027-03-29T06:30:00")));
        const RouteEngine::Result evening = route("2027-03-28T18:30:00");
        QVERIFY(isDirect(evening));
        QCOMPARE(closures(evening).front().from, at("2027-03-29T06:00:00"));
    }

    /** Bicycles have other rules, and nobody has an hour for them yet */
    void leavesOthersAlone() {
        RouteEngine::Request request =
            this->request(place(School, west), place(School, east), clock_at("2027-01-13T08:30:00"));
        request.costing = "bicycle";
        const RouteEngine::Result route = calculate(request);
        QVERIFY(route.status != RouteEngine::Status::Failed);
        QVERIFY(closures(route).empty());
    }
};

QTEST_GUILESS_MAIN(TestRoadHours)
#include "testRoadHours.moc"
