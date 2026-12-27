#include <QTest>

#include <algorithm>
#include <vector>

#include "core/lane_guidance.h"
#include "lane_text.h"

using Roads = std::vector<LaneJunction::Road>;
Q_DECLARE_METATYPE(LaneJunction)

/** Which lanes are right at a junction, there is no route and no map. Each case is also tested in a mirror, so it
 * doesn't matter on which side one drives. */
class TestLaneGuidance : public QObject {
    Q_OBJECT

    static LaneJunction mirror(LaneJunction junction) {
        junction.route.angle *= -1;
        for (LaneJunction::Road &road : junction.others) road.angle *= -1;
        return junction;
    }

    static Lanes mirror(Lanes lanes) {
        std::ranges::reverse(lanes);
        for (Lane &lane : lanes) {
            lane.arrows = LaneText::mirror(lane.arrows);
            lane.used = LaneText::mirror(lane.used);
        }
        return lanes;
    }

   private slots:
    void findsLanes_data() {
        QTest::addColumn<QByteArray>("arrows");
        QTest::addColumn<LaneJunction>("junction");
        QTest::addColumn<QByteArray>("expected"); /* empty if nothing is shown */
        const auto row = [](const char *name, const char *arrows, const LaneJunction &junction, const char *expected) {
            QTest::newRow(name) << QByteArray(arrows) << junction << QByteArray(expected);
        };
        const LaneJunction::Road exit{.angle = -6, .isRamp = true}, service{.angle = 85, .isMinor = true};
        const Roads crossing{{0}, {90}}, left{{-90}, {0}};

        /* a motorway where two roads separate, none of them goes straight on */
        row("split to the left", "sl|sl|sr|sr", {{-9}, {{8}}}, "*sl|*sl|sr|sr");
        row("split to the right", "sl|sl|sr|sr", {{8}, {{-9}}}, "sl|sl|*sr|*sr");
        row("split, one lane for both", "sl|sl;sr|sr", {{-9}, {{8}}}, "*sl|*sl;sr|sr");
        row("split, the main road goes on", "T|T|sr", {{0}, {{14}}}, "*T|*T|sr");

        /* the exit has an arrow to the left, but it hardly turns off */
        row("exit with two lanes", "sl|sl;T|T|T", {exit, {{1}}}, "*sl|*sl;T|T|T");
        row("past an exit with two lanes", "sl|sl;T|T|T", {{1}, {exit}}, "sl|*sl;T|*T|*T");
        row("exit with a usual arrow", "L|T|T", {exit, {{1}}}, "*L|T|T");
        row("exit at a bend", "sl|T|T", {{.angle = -2, .isRamp = true}, {{4}}}, "*sl|T|T");
        row("exit without its arrow", "T|T|T", {exit, {{1}}}, "");
        row("only arrows for the exit", "||", {exit, {{1}}}, "");

        row("left", "L|T|R", {{-88}, crossing}, "*L|T|R");
        row("through", "L|T|R", {{0}, {{-88}, {90}}}, "L|*T|R");
        row("one lane for two roads", "L;T|T;R", {{0}, {{-88}, {90}}}, "*L;T|*T;R");
        row("one lane for two roads, left", "L;T|T;R", {{-88}, crossing}, "*L;T|T;R");
        row("all to the right", "R|R", {{95}, {}}, "*R|*R");
        row("sharp and usual", "SR|R", {{130}, {{60}}}, "");
        row("slight and usual", "sl|L|T", {{-90}, {{-40}, {0}}}, "");
        row("in order", "L|sl|T", {{-90}, {{-40}, {0}}}, "*L|sl|T");
        row("in order, slight", "L|sl|T", {{-40}, {{-90}, {0}}}, "L|*sl|T");
        row("a T junction", "L|R", {{-80}, {{92}}}, "*L|R");
        row("no arrow for the driveway", "T|T|R", {{0}, {service, {100}}}, "*T|*T|R");
        row("into the driveway", "T|T", {service, {{0}}}, "");

        /* the lane without an arrow usually goes ahead, but the driver only hears of it as the second choice */
        row("a lane without an arrow", "L||", {{0}, {{-90}}}, "");
        row("one of the lanes without an arrow", "L||T", {{0}, {{-90}}}, "L|?|*T");
        row("a lane without an arrow, left", "L||T", {{-90}, {{0}}}, "*L||T");
        row("a lane that ends", "T|T|ml", {{0}, {{50}}}, "*T|*T|?ml");
        row("a lane that ends, right", "R|T|ml", {{90}, {{0}}}, "");
        row("ends beside a wrong lane", "T|R|ml", {{0}, {{90}}}, "");
        row("a lane without an arrow beside the exit", "|sl;T||", {exit, {{1}}}, "");

        /* what doesn't fit */
        row("one lane", "L", {{-90}, {{0}}}, "");
        row("no lane", "", {{-90}, {{0}}}, "");
        row("no arrow to the right", "L|T", {{90}, {{-90}, {0}}}, "");
        row("only a road to the right", "L|L", {{90}, {}}, "");
        row("crossed lanes", "R|L", {{-90}, {{90}}}, "");
        row("crossed lanes with two arrows", "T;R|L;T", {{0}, {{-90}, {90}}}, "");
        row("crossed turns beside a usual lane", "R|T|R", {{0}, {{90}}}, "");
        row("an arrow for two roads", "L|T", {{-60}, {{-110}, {0}}}, "");
        row("two roads straight on", "T|T|R", {{-10}, {{10}, {90}}}, "");
        row("the main road bends the other way", "T|T|R", {{-30}, {{2}, {90}}}, "");
        row("the arrows point back", "R|R", {{-60}, {{60}}}, "");

        row("turn around", "U|T|T", {{0}, {{-90}}, true}, "*U|T|T");
        row("turn around over a link", "L;U|T|T", {{-172}, {{0}}}, "*L;U|T|T");
        row("turn around from the lane to the left", "L|T|T", {{-172}, {{0}}}, "");
        row("a road back doesn't matter", "L|T|R", {{-88}, {{0}, {90}, {-175}}}, "*L|T|R");

        /* the angles are the ones between the entry and the exits */
        row("roundabout, first exit", "L|T|R", {{-90}, crossing}, "*L|T|R");
        row("roundabout, second exit", "L;T|R", {{5}, {{-85}, {95}}}, "*L;T|R");
        row("roundabout, third exit", "L;T|R", {{95}, {{-85}, {5}}}, "L;T|*R");
        row("roundabout, too many exits", "L|T|R", {{60}, {{-90}, {0}, {120}}}, "");
        row("roundabout, back", "L|T|R", {{179}, left}, "");
        row("roundabout, back with an arrow", "L|T|R;U", {{179}, left}, "L|T|*R;U");
    }

    void findsLanes() {
        QFETCH(QByteArray, arrows);
        QFETCH(LaneJunction, junction);
        QFETCH(QByteArray, expected);
        std::vector<LaneArrows> lanes = arrows.isEmpty() ? std::vector<LaneArrows>() : LaneText::parse(arrows);
        const Lanes found = find_lanes(lanes, junction);
        QCOMPARE(LaneText::of(found), expected);
        for (const Lane &lane : found) {
            QCOMPARE(lane.used == 0, lane.advice != LaneAdvice::Recommended);
            QCOMPARE(lane.used & ~lane.arrows, 0);
        }

        std::ranges::reverse(lanes);
        for (LaneArrows &lane : lanes) lane = LaneText::mirror(lane);
        QCOMPARE(LaneText::of(mirror(find_lanes(lanes, mirror(junction)))), expected);
    }

    void prefersLanesForTheNextTurn_data() {
        using enum NextLanes::Side;
        QTest::addColumn<QByteArray>("lanes");
        QTest::addColumn<NextLanes::Side>("side");
        QTest::addColumn<QByteArray>("next"); /* empty if they aren't known */
        QTest::addColumn<QByteArray>("expected");
        const auto row = [](const char *name, const char *lanes, NextLanes::Side side, const char *next,
                            const char *expected) {
            QTest::newRow(name) << QByteArray(lanes) << side << QByteArray(next) << QByteArray(expected);
        };
        row("nothing follows", "*L|*L|T", Any, "", "*L|*L|T");
        row("left and at once right", "*L|*L|T", Right, "", "?L|*L|T");
        row("left and at once left again", "*L|*L|T", Left, "", "*L|?L|T");
        row("only one lane is right", "*L|T|T", Right, "", "*L|T|T");
        row("three lanes", "L|*T|*T|*T", Right, "", "L|?T|?T|*T");
        row("through, and the left one leaves then", "*T|*T|*T", Any, "L|*T|*T", "?T|*T|*T");
        row("the lanes tell more than the side", "*L|*L|T", Right, "*L;R|*R", "*L|*L|T");
        row("the same number of lanes", "*R|*R", Left, "*L|T", "*R|?R");
        row("another number of lanes", "*R|*R", Any, "L|T|*R", "?R|*R");
        row("two of three lanes", "*T|*T|*T", Any, "L|T|*R|*R", "?T|*T|*T");
        row("there are more lanes at the next junction", "*T|*T", Any, "*T|*T|R", "*T|*T");
        row("another number of lanes, the ones in the middle", "*T|*T", Any, "L|*T|R", "*T|*T");
        row("another number of lanes, on both sides", "*T|*T|*T", Any, "*T|T|T|*T", "*T|*T|*T");
        row("the possible ones stay", "?|*T|*T|R", Right, "", "?|?T|*T|R");
    }

    void prefersLanesForTheNextTurn() {
        QFETCH(QByteArray, lanes);
        QFETCH(NextLanes::Side, side);
        QFETCH(QByteArray, next);
        QFETCH(QByteArray, expected);
        const Lanes nextLanes = next.isEmpty() ? Lanes() : LaneText::lanes(next);
        Lanes result = LaneText::lanes(lanes);
        prefer_lanes(result, {side, nextLanes});
        QCOMPARE(LaneText::of(result), expected);

        const Lanes nextMirrored = mirror(nextLanes);
        using enum NextLanes::Side;
        result = mirror(LaneText::lanes(lanes));
        prefer_lanes(result, {side == Left ? Right : side == Right ? Left : Any, nextMirrored});
        QCOMPARE(LaneText::of(mirror(result)), expected);
    }

    /** Left with two lanes, and then at once right with two others */
    void twoTurnsInARow() {
        const Lanes second = find_lanes(LaneText::parse("L|R"), {{88}, {{-90}}});
        QCOMPARE(LaneText::of(second), "L|*R");
        Lanes first = find_lanes(LaneText::parse("L|L;T|T"), {{-90}, {{0}}});
        QCOMPARE(LaneText::of(first), "*L|*L;T|T");
        prefer_lanes(first, {.lanes = second});
        QCOMPARE(LaneText::of(first), "?L|*L;T|T");
    }

    void knowsWhetherTheDriverHasToChoose() {
        QVERIFY(!has_choice({}));
        QVERIFY(!has_choice(LaneText::lanes("*T|*T")));
        QVERIFY(has_choice(LaneText::lanes("*T|?T")));
        QVERIFY(has_choice(LaneText::lanes("L|*T")));
    }

    void knowsOnWhichSideTheLanesAreWrong() {
        using enum NextLanes::Side;
        const Lanes exit = LaneText::lanes("sl|sl|*T|?T");
        QVERIFY(is_side_wrong(exit, Left));
        QVERIFY(!is_side_wrong(exit, Right)); /* it isn't the best one, but it goes there */
        QVERIFY(!is_side_wrong(exit, Any));
        QVERIFY(is_side_wrong(mirror(exit), Right));
        QVERIFY(!is_side_wrong(mirror(exit), Left));
        QVERIFY(!is_side_wrong({}, Left));
    }

    void leavesOutLanesOfAWideRoad_data() {
        QTest::addColumn<QByteArray>("lanes");
        QTest::addColumn<int>("first");
        QTest::addColumn<int>("count");
        QTest::newRow("no lanes") << QByteArray("L") << 0 << 1;
        QTest::newRow("enough space") << QByteArray("L|T|T|*R") << 0 << 4;
        QTest::newRow("at the left edge") << QByteArray("*L|L|T|T|T|R") << 0 << 4;
        QTest::newRow("at the right edge") << QByteArray("L|L|T|T|T|*R") << 2 << 4;
        QTest::newRow("in the middle") << QByteArray("L|L|T|*T|*T|R|R") << 2 << 4;
        QTest::newRow("no space beside them") << QByteArray("L|*T|*T|?T|*T|R") << 1 << 4;
        QTest::newRow("too many") << QByteArray("*T|*T|*T|*T|*T|R") << 0 << 0;
        QTest::newRow("all are wrong") << QByteArray("T|T|T|T|T|R") << 0 << 0;
    }

    void leavesOutLanesOfAWideRoad() {
        QFETCH(QByteArray, lanes);
        QFETCH(int, first);
        QFETCH(int, count);
        const LaneRange range = visible_lanes(LaneText::lanes(lanes), 4);
        QCOMPARE(static_cast<int>(range.first), first);
        QCOMPARE(static_cast<int>(range.count), count);
    }
};

QTEST_GUILESS_MAIN(TestLaneGuidance)
#include "testLaneGuidance.moc"
