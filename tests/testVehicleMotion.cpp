#include <QTest>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <numbers>
#include <optional>
#include <random>
#include <vector>

#include "core/coordinates.h"
#include "core/way_ahead.h"
#include "renderer3d/vehicle_motion.h"

namespace {

constexpr double frame = 1 / 60.0;

const QPointF origin = mercator_from_geo({.lat = 51.5, .lng = 0});
const double scale = mercator_scale(origin.y());

double length(QPointF p) { return std::hypot(p.x(), p.y()); }
double angle_between(double a, double b) { return std::abs(std::remainder(a - b, 360)); }
/** Meters to the east and the north of the origin */
QPointF on_map(QPointF place) { return origin + place * scale; }
Point2i to_core(QPointF place) { return {qRound(on_map(place).x()), qRound(on_map(place).y())}; }
QPointF to_place(QPointF map) { return (map - origin) / scale; }

VehicleMotion::Time at(double seconds) {
    return VehicleMotion::Time(
        std::chrono::duration_cast<VehicleMotion::Time::duration>(std::chrono::duration<double>(seconds + 1000)));
}

/** A road in meters */
class Road {
   public:
    std::vector<QPointF> points;

    explicit Road(std::vector<QPointF> line) : points(std::move(line)) {}

    double size() const {
        double ret = 0;
        for (size_t i = 1; i < points.size(); i++) ret += length(points[i] - points[i - 1]);
        return ret;
    }
    /** The place after some meters, and the index of the next point */
    std::pair<QPointF, size_t> place(double distance) const {
        for (size_t i = 1; i < points.size(); i++) {
            const QPointF line = points[i] - points[i - 1];
            if (distance < length(line)) return {points[i - 1] + line * (distance / length(line)), i};
            distance -= length(line);
        }
        return {points.back(), points.size()};
    }
    double direction(double distance) const {
        const size_t next = std::min(place(distance).second, points.size() - 1);
        const QPointF line = points[next] - points[next - 1];
        return std::atan2(line.x(), line.y()) * 180 / std::numbers::pi;
    }
    /** How far something is away from the road */
    double distanceTo(QPointF p) const {
        double ret = std::numeric_limits<double>::infinity();
        for (size_t i = 1; i < points.size(); i++) {
            const QPointF a = points[i - 1], line = points[i] - a;
            const double part = std::clamp(QPointF::dotProduct(p - a, line) / QPointF::dotProduct(line, line), 0., 1.);
            ret = std::min(ret, length(p - a - line * part));
        }
        return ret;
    }
    /** What the core tells about a vehicle that follows it */
    NavitVehicleState state(double distance, double speed, double seconds, bool is_route = true) const {
        const auto [p, next] = place(distance);
        const GeoCoord geo = geo_from_mercator(on_map(p));
        NavitVehicleState ret{
            .valid = true,
            .position = {.lng = geo.lng, .lat = geo.lat},
            .direction = direction(distance),
            .speed = speed * 3.6,
            .time = at(seconds)};
        double covered = 0;
        for (size_t i = next; i < points.size() && covered < WayAhead::max_distance; i++) {
            covered += length(points[i] - (i == next ? p : points[i - 1]));
            ret.ahead.push_back(to_core(points[i]));
        }
        if (is_route) ret.progress = RouteProgress{.route = 1, .position = to_core(p)};
        return ret;
    }
};

/** Bends to both sides, a roundabout and a turn */
Road winding() {
    std::vector<QPointF> line = {{0, 0}, {0, 60}};
    const auto arc = [&](QPointF center, double radius, double from, double to) {
        for (int i = 0; i <= 12; i++) {
            const double angle = (from + (to - from) * i / 12) * std::numbers::pi / 180;
            line.push_back(center + QPointF(std::sin(angle), std::cos(angle)) * radius);
        }
    };
    arc({40, 60}, 40, -90, 0);
    arc({150, 140}, 40, 180, 90);
    line.push_back({190, 200});
    /* around the roundabout clockwise to the third exit */
    arc({190, 215}, 14, -170, 80);
    line.push_back({300, 218});
    line.push_back({300, 100});
    line.push_back({900, 100});
    line.push_back({900, 3000});
    return Road(line);
}

/** Follows a vehicle, and looks at each frame */
struct View {
    VehicleMotion motion;
    double time = 0;
    std::optional<VehicleMotion::Sample> last;

    using Check = std::function<void(const VehicleMotion::Sample &)>;
    void run(double seconds, const Check &check = {}) {
        for (const double end = time + seconds - frame / 2; time < end;) {
            time += frame;
            last = motion.sample(at(time));
            if (check) check(*last);
        }
    }
    QPointF place() { return to_place(motion.sample(at(time)).position); }
};

}  // namespace

#define VERIFY_LESS(value, limit) QVERIFY2((value) < (limit), qPrintable(QString::number(value)))

/** One position is received each second in most cases */
class TestVehicleMotion : public QObject {
    Q_OBJECT

   private slots:
    /** At the end of a tunnel, where the position was estimated and the vehicle was faster or slower */
    void goesOnSmoothlyAfterAnEstimate_data() {
        QTest::addColumn<double>("ahead");
        QTest::newRow("much too far") << 180.;
        QTest::newRow("a bit too far") << 40.;
        QTest::newRow("too late") << -170.;
    }
    void goesOnSmoothlyAfterAnEstimate() {
        QFETCH(double, ahead);
        const Road road({{0, 0}, {0, 5000}});
        constexpr double speed = 20;
        View view;
        double real = 500;
        for (int i = 0; i < 30; i++, real += speed) {
            const bool estimated = i < 5;
            NavitVehicleState state = road.state(real + (estimated ? ahead : 0), speed, view.time);
            state.estimated = estimated;
            view.motion.addFix(state);
            double last = view.place().y();
            view.run(1, [&](const VehicleMotion::Sample &sample) {
                const double now = to_place(sample.position).y();
                QVERIFY2(now >= last - 0.1, qPrintable(QString("back from %1 to %2").arg(last).arg(now)));
                /* it doesn't jump, either */
                VERIFY_LESS(now - last, std::max(speed, std::abs(ahead)) * 1.5 * frame);
                last = now;
            });
            if (QTest::currentTestFailed()) return;
        }
        VERIFY_LESS(std::abs(view.place().y() - real), 2.);
    }

    void constantSpeedHasNoLag_data() {
        QTest::addColumn<double>("speed");
        QTest::addColumn<bool>("noise");
        QTest::addColumn<double>("limit");
        QTest::newRow("slow") << 3.0 << false << 0.1;
        QTest::newRow("city") << 14.0 << false << 0.1;
        QTest::newRow("motorway") << 36.0 << false << 0.1;
        /* the demo vehicle has another speed at each position */
        QTest::newRow("wrong speed") << 11.1 << true << 3.0;
    }
    void constantSpeedHasNoLag() {
        QFETCH(double, speed);
        QFETCH(bool, noise);
        QFETCH(double, limit);
        const Road road({{0, 0}, {0, 5000}});
        std::mt19937 random(1);
        View view;
        double error = 0, fastest = 0;
        for (int second = 0; second < 60; second++) {
            const double wrong = noise ? (random() % 5 + 1) / 3.6 * (random() % 2 ? 1 : -1) : 0;
            QCOMPARE(view.motion.addFix(road.state(speed * second, speed + wrong, second)), second == 0);
            QPointF before = view.place();
            view.run(1, [&](const VehicleMotion::Sample &sample) {
                const QPointF place = to_place(sample.position);
                error = std::max(error, length(place - road.place(speed * view.time).first));
                fastest = std::max(fastest, length(place - before) / (speed * frame));
                before = place;
                QVERIFY(sample.moving);
            });
        }
        VERIFY_LESS(error, limit);
        VERIFY_LESS(fastest, noise ? 1.25 : 1.01); /* the speed itself is up to 13 % wrong */
    }

    /** With traffic lights and bends. The positions are exact, but nobody knows that the driver brakes. The vehicle is
     * too fast for a moment then, also if this is compared with what is driven in the same frame. */
    void drivesLikeTheDriver_data() {
        QTest::addColumn<double>("limit");
        QTest::addColumn<bool>("is_route");
        QTest::newRow("city, route") << 14.0 << true;
        QTest::newRow("city, street") << 14.0 << false;
        QTest::newRow("motorway") << 36.0 << true;
    }
    void drivesLikeTheDriver() {
        QFETCH(double, limit);
        QFETCH(bool, is_route);
        const Road road = limit > 20 ? Road({{0, 0}, {0, 4000}, {2000, 8000}}) : winding();
        View view;
        double distance = 0, speed = 0, error = 0, off = 0, turn = 0, fastest = 0;
        int frames = 0, too_fast = 0;
        view.motion.addFix(road.state(0, 0, 0, is_route));
        VehicleMotion::Sample before = view.motion.sample(at(0));
        for (int second = 0; second < 179; second++) {
            const bool stops = second % 60 > 45;
            view.motion.addFix(road.state(distance, speed, second, is_route));
            view.run(1, [&](const VehicleMotion::Sample &sample) {
                speed += std::clamp((stops ? 0 : limit) - speed, -3 * frame, 2 * frame);
                distance += speed * frame;
                const QPointF place = to_place(sample.position), step = place - to_place(before.position);
                error = std::max(error, length(place - road.place(distance).first));
                off = std::max(off, road.distanceTo(place));
                if (speed > 5) {
                    const double part = length(step) / (speed * frame);
                    fastest = std::max(fastest, part);
                    frames++;
                    too_fast += part > 1.2;
                }
                turn = std::max(turn, angle_between(sample.heading, before.heading));
                before = sample;
            });
        }
        QVERIFY(road.size() > distance && distance > 1000);
        VERIFY_LESS(error, 2.5);
        VERIFY_LESS(off, 0.7); /* the coordinates are rounded */
        VERIFY_LESS(fastest, 1.4);
        QVERIFY(frames > 5000);
        VERIFY_LESS(double(too_fast) / frames, 0.02);
        VERIFY_LESS(turn, 10); /* the smallest roundabout is 28 m wide */
        /* it stands now, and isn't moved back if it is a bit too far */
        QCOMPARE(speed, 0);
        const QPointF place = view.place();
        VERIFY_LESS(length(place - road.place(distance).first), 1);
        view.motion.addFix(road.state(distance, 0, 179, is_route));
        view.run(5);
        QVERIFY(!view.last->moving);
        VERIFY_LESS(length(view.place() - place), 0.5);
    }

    /** It gets slower, and isn't moved backwards when the position is there */
    void lateFix_data() {
        QTest::addColumn<double>("late");
        QTest::addColumn<double>("driven"); /**< In seconds with the full speed */
        QTest::newRow("a bit") << 1.2 << 1.2;
        QTest::newRow("late") << 2.5 << 2.5;
        QTest::newRow("too late") << 6.0 << 6.0;
        QTest::newRow("the vehicle was braking") << 6.0 << 1.0;
    }
    void lateFix() {
        QFETCH(double, late);
        QFETCH(double, driven);
        const double speed = 20;
        const Road road({{0, 0}, {0, 5000}});
        View view;
        view.motion.addFix(road.state(0, speed, 0));
        double last = view.place().y(), last_step = speed * frame;
        const auto check = [&](const VehicleMotion::Sample &sample) {
            const double step = to_place(sample.position).y() - last;
            QVERIFY2(step >= -1e-6, qPrintable(QString("%1 s: %2 m").arg(view.time).arg(step)));
            last += step;
            /* without a stop from one frame to the next */
            if (view.time < late) QVERIFY(std::abs(step - last_step) < speed * frame * 0.02);
            last_step = step;
        };
        view.run(late, check);
        if (QTest::currentTestFailed()) return;
        VERIFY_LESS(last, speed * 3 + 0.01);
        if (late > 4) QVERIFY(!view.last->moving && last > speed * 3 - 0.01);
        for (double distance = speed * driven; view.time < late + 10; distance += speed) {
            view.motion.addFix(road.state(distance, speed, view.time));
            if (distance > speed * driven + 5 * speed) VERIFY_LESS(std::abs(view.place().y() - distance), speed * 0.3);
            view.run(1, check);
            if (QTest::currentTestFailed()) return;
        }
    }

    void jumps() {
        const Road road({{0, 0}, {0, 5000}});
        View view;
        QVERIFY(!view.motion.isValid());
        QVERIFY(view.motion.addFix(road.state(0, 10, 0)));
        QVERIFY(view.motion.isValid());
        view.run(1);
        /* close enough to have been driven there */
        QVERIFY(!view.motion.addFix(road.state(400, 10, 1)));
        VERIFY_LESS(view.place().y(), 11);
        view.run(1);
        QVERIFY(view.motion.addFix(road.state(1500, 0, 2)));
        VERIFY_LESS(length(view.place() - QPointF(0, 1500)), 0.01);
        view.run(1);
        QVERIFY(!view.last->moving);
        VERIFY_LESS(length(view.place() - QPointF(0, 1500)), 0.01);
    }

    /** Neither a speed that is always 0 nor noise is a reason to move it */
    void parked() {
        View view;
        std::mt19937 random(1);
        std::uniform_real_distribution<double> noise(-2, 2), direction(0, 360);
        const auto state = [&](QPointF place, double heading) {
            const GeoCoord geo = geo_from_mercator(on_map(place));
            return NavitVehicleState{
                .valid = true,
                .position = {.lng = geo.lng, .lat = geo.lat},
                .direction = heading,
                .time = at(view.time)};
        };
        view.motion.addFix(state({0, 0}, 33));
        const VehicleMotion::Sample parked = view.motion.sample(at(0));
        QCOMPARE(parked.heading, 33);
        QVERIFY(!parked.moving);
        for (int i = 0; i < 100; i++) {
            view.motion.addFix(state({noise(random), noise(random)}, direction(random)));
            view.run(1, [&](const VehicleMotion::Sample &sample) { QCOMPARE(sample, parked); });
            if (QTest::currentTestFailed()) return;
        }
        /* a single wrong position doesn't make it drive away */
        view.motion.addFix(state({0, 20}, 0));
        view.run(1);
        view.motion.addFix(state({0, 0}, 0));
        view.run(1);
        view.motion.addFix(state({0, 0}, 0));
        view.run(20, [&](const VehicleMotion::Sample &sample) { VERIFY_LESS(length(to_place(sample.position)), 20); });
        VERIFY_LESS(length(view.place()), 10);
        QVERIFY(!view.last->moving);
    }

    /** It isn't sure where it is, but the route has to begin at the place where it is shown */
    void parkedOnTheRoute() {
        const Road road({{0, 0}, {0, 1000}});
        View view;
        view.motion.addFix(road.state(100, 0, 0));
        for (int i = 1; i < 40; i++) {
            view.run(1);
            const double distance = 100 + 4.5 * std::min(1.0, i / 10.0);
            view.motion.addFix(road.state(distance, 0, view.time));
            const VehicleMotion::Sample sample = view.motion.sample(at(view.time));
            QVERIFY(!sample.moving);
            const Point2i start = sample.progress->position;
            VERIFY_LESS(length(QPointF(start.x, start.y + sample.ahead) - sample.position) / scale, 0.5);
        }
        /* another route is used at once */
        NavitVehicleState state = road.state(104.5, 0, view.time);
        state.progress->route = 2;
        view.motion.addFix(state);
        QCOMPARE(view.motion.sample(at(view.time)).progress->route, 2);
        view.run(20);
        QVERIFY(!view.last->moving);
        VERIFY_LESS(length(view.place() - QPointF(0, 104.5)), 0.5);
    }

    /** Some receivers only know the position. The direction is always the north then, the vehicle drives south. */
    void speedIsNotReported_data() {
        QTest::addColumn<double>("speed");
        QTest::addColumn<int>("rate"); /**< Positions per second */
        for (const int rate : {1, 2, 5, 10}) {
            for (const double speed : {8.0, 15.0, 30.0})
                QTest::addRow("%d Hz, %d m/s", rate, int(speed)) << speed << rate;
        }
    }
    void speedIsNotReported() {
        QFETCH(double, speed);
        QFETCH(int, rate);
        for (const bool on_street : {false, true}) {
            View view;
            for (int i = 0; i < 20 * rate; i++) {
                const double second = double(i) / rate;
                NavitVehicleState state = Road({{0, 0}, {0, -5000}}).state(speed * second, 0, second, false);
                state.direction = 0;
                /* the street is used in the wrong direction because of that */
                state.ahead.clear();
                if (on_street) state.ahead = {to_core({0, 200})};
                view.motion.addFix(state);
                double error = 0, back = 0, last = view.place().y();
                view.run(1.0 / rate, [&](const VehicleMotion::Sample &sample) {
                    const double y = to_place(sample.position).y();
                    error = std::max(error, std::abs(y + speed * view.time));
                    back = std::max(back, y - last);
                    last = y;
                });
                VERIFY_LESS(back, 0.01);
                if (second < 10) continue;
                VERIFY_LESS(error, 0.5);
                VERIFY_LESS(angle_between(view.last->heading, 180), 1);
            }
            /* it stops where it should have been a second later, and doesn't look into the direction of the receiver */
            const double end = view.place().y();
            NavitVehicleState state = Road({{0, 0}, {0, -5000}}).state(speed * view.time, 0, 0, false);
            state.direction = 0;
            state.ahead.clear();
            if (on_street) state.ahead = {to_core({0, 200})};
            for (int i = 0; i < 20 * rate; i++) {
                state.time = at(view.time);
                view.motion.addFix(state);
                view.run(1.0 / rate);
            }
            QVERIFY(!view.last->moving);
            VERIFY_LESS(angle_between(view.last->heading, 180), 1);
            VERIFY_LESS(std::abs(view.place().y() - end), 10);
        }
    }

    /** The prediction follows the route, but the driver doesn't */
    void wrongTurn() {
        const double speed = 10, corner = 95;
        const Road route({{0, 0}, {0, 100}, {500, 100}}), street({{0, 0}, {0, 100}, {-500, 100}});
        View view;
        double farthest = 0;
        for (int second = 0; second < 20; second++) {
            const double distance = corner - 5 * speed + speed * second;
            const bool left = distance > 100;
            view.motion.addFix((left ? street : route).state(distance, speed, second, !left));
            QCOMPARE(view.motion.sample(at(view.time)).progress.has_value(), !left);
            QPointF before = view.place();
            view.run(1, [&](const VehicleMotion::Sample &sample) {
                const QPointF place = to_place(sample.position);
                farthest = std::max(farthest, length(place - before));
                before = place;
                if (distance > 100 + 2 * speed) VERIFY_LESS(street.distanceTo(place), 1);
            });
            if (distance > 100 + 4 * speed) VERIFY_LESS(length(before - street.place(distance + speed).first), 1);
        }
        /* it was up to 10 m away and got there in some frames, not at once */
        VERIFY_LESS(farthest, 1);
        VERIFY_LESS(angle_between(view.last->heading, 270), 0.1);
    }

    /** The same position comes again with the new route */
    void newRoute() {
        const double speed = 10;
        const Road before({{0, 0}, {0, 100}, {500, 100}}), after({{0, 0}, {0, 100}, {-500, 100}});
        View view;
        view.motion.addFix(before.state(92, speed, 0));
        view.run(0.5);
        const VehicleMotion::Sample shown = *view.last;
        NavitVehicleState state = after.state(92, speed, 0);
        state.progress->route = 2;
        QVERIFY(!view.motion.addFix(state));
        const VehicleMotion::Sample sample = view.motion.sample(at(view.time));
        VERIFY_LESS(length(sample.position - shown.position), 1e-6);
        QCOMPARE(sample.progress->route, 2);
        VERIFY_LESS(std::abs(sample.ahead - 5 * scale), 1);
        view.run(1.5, [&](const VehicleMotion::Sample &s) { VERIFY_LESS(after.distanceTo(to_place(s.position)), 1); });
        VERIFY_LESS(length(view.place() - after.place(112).first), 1.5);
    }

    /** The route goes back on the same street */
    void turnsAround() {
        const double speed = 8;
        const Road road({{0, 0}, {0, 200}, {0, 0}, {0, -300}});
        View view;
        for (int second = 0; second < 50; second++) {
            view.motion.addFix(road.state(speed * second + 3, speed, second));
            view.run(1, [&](const VehicleMotion::Sample &sample) {
                const double distance = speed * view.time + 3;
                VERIFY_LESS(length(to_place(sample.position) - road.place(distance).first), 1);
                /* how far it is on the route has to be right, both ways are at the same place */
                VERIFY_LESS(std::abs(sample.ahead / scale - (distance - speed * second - 3)), 1);
            });
            if (QTest::currentTestFailed()) return;
        }
        VERIFY_LESS(angle_between(view.last->heading, 180), 0.1);
    }

    /** The route goes into a side street and back. One position is matched to the street behind that, which is also a
     * place on the route, but the vehicle can't be there already. */
    void doesNotSkipADetour() {
        const double speed = 5;
        const Road road({{40, 0}, {0, 0}, {3, -30}, {0, 0}, {-10, 30}});
        const Road street({{-10, 30}, {0, 0}});
        View view;
        view.motion.addFix(road.state(30, speed, 0));
        view.run(1);
        view.motion.addFix(street.state(street.size() - 8, speed, 1, false));
        QPointF before = view.place();
        view.run(1, [&](const VehicleMotion::Sample &sample) {
            const QPointF place = to_place(sample.position);
            VERIFY_LESS(length(place - before), 2.5 * speed * frame);
            before = place;
        });
        VERIFY_LESS(length(view.place()), 15);
    }

    /** With a compass the direction stays the same while the vehicle goes back */
    void reverses() {
        const Road road({{0, 0}, {0, 500}});
        View view;
        for (int second = 0; second < 20; second++) {
            view.motion.addFix(road.state(200 - 4 * second, 4, second, false));
            view.run(1);
        }
        VERIFY_LESS(std::abs(view.place().y() - (200 - 4 * 20)), 10);
        VERIFY_LESS(view.last->heading, 0.1);
    }

    /** It stops there, and not somewhere behind the destination */
    void routeEnds() {
        const Road road({{0, 0}, {0, 100}});
        View view;
        view.motion.addFix(road.state(90, 15, 0));
        view.run(3, [&](const VehicleMotion::Sample &sample) { VERIFY_LESS(to_place(sample.position).y(), 100.5); });
        QVERIFY(!view.last->moving);
        view.motion.addFix(road.state(100, 0, 3));
        view.run(3);
        QVERIFY(!view.last->moving);
        VERIFY_LESS(length(view.place() - QPointF(0, 100)), 0.5);
    }

    /** The errors of a receiver change slowly */
    void noisyPositions() {
        const double speed = 14;
        const Road road({{0, 0}, {0, 5000}});
        std::mt19937 random(1);
        std::normal_distribution<double> normal;
        View view;
        double noise = 0, longest = 0;
        for (int second = 0; second < 200; second++) {
            noise = 0.8 * noise + 0.6 * 4 * normal(random);
            view.motion.addFix(road.state(std::max(0.0, speed * second + noise), speed, second));
            double last = view.place().y();
            view.run(1, [&](const VehicleMotion::Sample &sample) {
                const double y = to_place(sample.position).y();
                QVERIFY(y >= last);
                longest = std::max(longest, y - last);
                last = y;
            });
            if (QTest::currentTestFailed()) return;
        }
        VERIFY_LESS(longest, speed * frame * 1.5);
    }
};

QTEST_GUILESS_MAIN(TestVehicleMotion)
#include "testVehicleMotion.moc"
