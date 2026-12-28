#pragma once

#include <QTest>

#include "core/tracking.h"

/**
 * @brief Both ways to find the street of a vehicle, see TrackingConfig::useHistory
 *
 * A test calls add_tracking_ways() in initTestCase_data(), so that everything runs with each of them, or in the _data()
 * of a single function.
 */
inline void add_tracking_ways() {
    QTest::addColumn<bool>("useHistory");
    QTest::newRow("last position") << false;
    QTest::newRow("history") << true;
}

/** @brief The one that the test runs with now, if it is for everything */
inline TrackingConfig tracking_way() {
    QFETCH_GLOBAL(bool, useHistory);
    return {.useHistory = useHistory};
}
