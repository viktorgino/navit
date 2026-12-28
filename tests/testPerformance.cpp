#include <QSignalSpy>
#include <QTest>

#include "core/performance.h"

/** How much Navit does on a device */
class TestPerformance : public QObject {
    Q_OBJECT

   private slots:
    void choosesForDevices_data() {
        QTest::addColumn<DeviceInfo>("device");
        QTest::addColumn<PerformancePreset>("preset");

        using enum PerformancePreset;
        const auto add = [](const char *name, int memory_mb, int cores, const char *graphics,
                            PerformancePreset preset) {
            QTest::newRow(name) << DeviceInfo{.memory_mb = memory_mb, .cores = cores, .graphics = graphics} << preset;
        };
        add("desktop", 32500, 16, "NVIDIA GeForce RTX 3060", High);
        add("laptop with 8 GB", 7900, 8, "Intel(R) UHD Graphics", High);
        add("before the first picture", 16000, 8, "", High);
        add("laptop with 4 GB", 3900, 4, "Intel(R) HD Graphics 520", Medium);
        add("two cores", 7900, 2, "Intel(R) HD Graphics", Medium);
        add("Raspberry Pi 5 with 8 GB", 8050, 4, "V3D 7.1.7.0", Medium);
        add("Raspberry Pi 4 with 4 GB", 3790, 4, "V3D 4.2.14.0", Medium);
        add("Raspberry Pi 4 with 2 GB", 1870, 4, "V3D 4.2.14.0", Low);
        add("Raspberry Pi 3", 920, 4, "VC4 V3D 2.1", Low);
        add("llvmpipe", 32500, 16, "llvmpipe (LLVM 19.1.0, 256 bits)", Low);
        add("WARP", 32500, 16, "Microsoft Basic Render Driver", Low);
        add("SwiftShader", 32500, 16, "Google SwiftShader", Low);
        add("nothing is known", 0, 0, "", High);
        QTest::newRow("software with any name") << DeviceInfo{.memory_mb = 32500, .cores = 16, .software = true} << Low;
    }

    void choosesForDevices() {
        QFETCH(DeviceInfo, device);
        const PresetChoice choice = choose_preset(device);
        QTEST(choice.preset, "preset");
        QVERIFY(!choice.reason.isEmpty());
    }

    void knowsThisDevice() {
        const DeviceInfo device = DeviceInfo::detect();
        QVERIFY(device.memory_mb > 100);
        QVERIFY(device.cores > 0);
        QVERIFY(device.graphics.isEmpty());
    }

    /** Somebody who has a computer sees the same as before there were presets */
    void changesNothingOnComputers() {
        const PerformanceValues high = performance_values(PerformancePreset::High);
        QCOMPARE(high.tiles, 96);
        QCOMPARE(high.tile_memory_mb, 128);
        QCOMPARE(high.uploads, 3);
        QCOMPARE(high.samples, 4);
        QCOMPARE(high.labels, 150);
        QCOMPARE(high.fade_ms, 400);
        QCOMPARE(high.pictures_per_second, 0);
        QVERIFY(high.buildings);
    }

    void presetsAreInOrder() {
        const PerformanceValues low = performance_values(PerformancePreset::Low),
                                medium = performance_values(PerformancePreset::Medium),
                                high = performance_values(PerformancePreset::High);
        const auto is_ordered = [&](auto value) { return low.*value <= medium.*value && medium.*value <= high.*value; };
        QVERIFY(is_ordered(&PerformanceValues::tiles));
        QVERIFY(is_ordered(&PerformanceValues::tile_memory_mb));
        QVERIFY(is_ordered(&PerformanceValues::uploads));
        QVERIFY(is_ordered(&PerformanceValues::samples));
        QVERIFY(is_ordered(&PerformanceValues::labels));
        QVERIFY(is_ordered(&PerformanceValues::map_cache_mb));
        QVERIFY(is_ordered(&PerformanceValues::buildings));
        QVERIFY(low.pictures_per_second > 0);
    }

    void followsTheUser() {
        const DeviceInfo computer{.memory_mb = 32000, .cores = 8};
        Performance performance({}, computer);
        const QSignalSpy spy(&performance, &Performance::changed);
        QCOMPARE(performance.preset(), PerformancePreset::High);

        performance.setDetails(Performance::Details::Less);
        QCOMPARE(performance.preset(), PerformancePreset::Low);
        QVERIFY(performance.values() == performance_values(PerformancePreset::Low));
        QCOMPARE(spy.count(), 1);
        performance.setDetails(Performance::Details::Less);
        QCOMPARE(spy.count(), 1);

        /* the graphics hardware is found while the user has chosen something, that doesn't undo it */
        performance.setGraphics("llvmpipe (LLVM 19.1.0, 256 bits)", false);
        performance.setDetails(Performance::Details::More);
        QCOMPARE(performance.preset(), PerformancePreset::High);
        performance.setDetails(Performance::Details::Automatic);
        QCOMPARE(performance.preset(), PerformancePreset::Low);
        QVERIFY(performance.device().software);
    }

    void followsTheConfiguration() {
        const DeviceInfo computer{.memory_mb = 32000, .cores = 8};
        NavitPerformanceConfig config;
        config.preset = "medium";
        config.buildings = false;
        for (std::size_t i = 0; i < config.numbers.size(); i++) {
            if (QLatin1StringView(config.numbers[i].name) == QLatin1StringView("tiles")) config.given[i] = 33;
        }
        Performance performance(config, computer);
        QCOMPARE(performance.preset(), PerformancePreset::Medium);
        QCOMPARE(performance.values().tiles, 33);
        QVERIFY(!performance.values().buildings);

        /* it isn't "auto", so the device doesn't matter */
        performance.setGraphics("Microsoft Basic Render Driver", true);
        QCOMPARE(performance.preset(), PerformancePreset::Medium);

        /* these win over each preset */
        performance.setDetails(Performance::Details::More);
        QCOMPARE(performance.preset(), PerformancePreset::High);
        QCOMPARE(performance.values().tiles, 33);
        QCOMPARE(performance.values().samples, 4);
        QVERIFY(!performance.values().buildings);
    }

    void tellsWhy() {
        QTest::ignoreMessage(
            QtInfoMsg, QRegularExpression("\"high\" because this device is fast enough.*32000 MB.*not known yet"));
        Performance performance({}, {.memory_mb = 32000, .cores = 8});
        QTest::ignoreMessage(QtInfoMsg, QRegularExpression("\"high\" because .* graphics: A fast one"));
        performance.setGraphics("A fast one", false);
        QTest::ignoreMessage(QtInfoMsg, QRegularExpression("\"low\" because the processor has to draw .*: llvmpipe"));
        performance.setGraphics("llvmpipe", false);
    }

    void savesWhatTheUserWants() {
        for (const auto details :
             {Performance::Details::Automatic, Performance::Details::Less, Performance::Details::More})
            QCOMPARE(Performance::fromString(Performance::toString(details)), details);
        QCOMPARE(Performance::fromString("something"), Performance::Details::Automatic);
    }
};

QTEST_APPLESS_MAIN(TestPerformance)
#include "testPerformance.moc"
