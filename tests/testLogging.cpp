#include <csignal>

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTest>

#include "config_loader.h"
#include "core/logging.h"
#include "core/performance.h"
#include "plugin_loader.h"

/* A sanitizer would end the program before the crash */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((no_sanitize("undefined")))
#endif
static void
crash() {
    volatile int *invalid = nullptr;
    *invalid = 1;
}

/* What this program does if it is started by one of the tests */
static int run_child(const QByteArray &action) {
    NavitLogging::init();
    if (action == "crash") crash();
    if (action == "fatal") qFatal("fatal error");
    if (action == "log") {
        NavitLogging::setLevels({{"navit.core", lvl_warning}});
        qCDebug(lcCore) << "debug of core";
        qCCritical(lcCore) << "error of core";
        qCDebug(lcMap) << "debug of map";
    }
    return 0;
}

static QByteArray start_child(const QByteArray &action, const QList<std::pair<QString, QString>> &variables = {}) {
    QProcess process;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert("NAVIT_TEST_CHILD", action);
    environment.insert("QT_FORCE_STDERR_LOGGING", "1");
    environment.remove("QT_LOGGING_RULES");
    environment.remove("NAVIT_LOGFILE");
    for (const auto &[name, value] : variables) environment.insert(name, value);
    process.setProcessEnvironment(environment);
    process.start(QCoreApplication::applicationFilePath(), QStringList());
    if (!process.waitForFinished(20000)) return "didn't finish";
    return "exit " + QByteArray::number(process.exitCode()) + '\n' + process.readAllStandardError();
}

static QStringList messages;
static void remember_message(QtMsgType, const QMessageLogContext &context, const QString &message) {
    messages += QString("%1 %2").arg(context.category, message);
}

class TestLogging : public QObject {
    Q_OBJECT

    /** Get the messages that a function logs */
    template <typename Function>
    static QStringList logged(Function function) {
        messages.clear();
        const QtMessageHandler handler = qInstallMessageHandler(remember_message);
        function();
        qInstallMessageHandler(handler);
        return messages;
    }

   private slots:
    void initTestCase() {
        qunsetenv("QT_LOGGING_RULES");
        NavitLogging::init();
    }
    void init() { NavitLogging::setLevels({{"navit", lvl_warning}}); }

    void setsLevels() {
        QVERIFY(!lcMap().isInfoEnabled() && lcMap().isWarningEnabled());

        NavitLogging::setLevels({{"map_binfile", lvl_debug}, {"global", lvl_error}, {"route", lvl_info}});
        QVERIFY(lcMap().isDebugEnabled());
        QVERIFY(lcRoute().isInfoEnabled() && !lcRoute().isDebugEnabled());
        QVERIFY(lcCore().isCriticalEnabled() && !lcCore().isWarningEnabled());

        NavitLogging::setLevels({{"navit", lvl_error}});
        QVERIFY(!lcMap().isWarningEnabled());
    }

    /** Nobody would know otherwise why the map has fewer details, also with the configuration of Navit */
    void alwaysTellsWhatFitsToTheDevice() {
        QVERIFY(lcPerformance().isInfoEnabled() && !lcPerformance().isDebugEnabled());
        NavitConfig config;
        QString error;
        QVERIFY2(ConfigLoader::loadNavit(NAVIT_TEST_CONFIG_DIR "/navit.json", config, &error), qPrintable(error));
        const QList<NavitLogging::Level> levels = PluginLoader::debugLevels(config.debug);
        QVERIFY(!levels.isEmpty());
        NavitLogging::setLevels(levels);
        const QStringList messages = logged([] { Performance({}, {.memory_mb = 32000, .cores = 8}); });
        QCOMPARE(messages.size(), 1);
        QVERIFY(messages[0].contains("\"high\" because"));
        /* unless somebody doesn't want it */
        NavitLogging::setLevels({{"navit", lvl_debug}, {"performance", lvl_warning}});
        QVERIFY(!lcPerformance().isInfoEnabled());
    }

    void doesNotChangeOtherCategories() {
        static const QLoggingCategory other("something.else");
        NavitLogging::setLevels({{"global", lvl_error}});
        QVERIFY(other.isDebugEnabled());
        NavitLogging::setLevels({{"something.*", lvl_error}});
        QVERIFY(!other.isWarningEnabled());
    }

    void complainsAboutUnknownNames() {
        const QStringList messages = logged([] { NavitLogging::setLevels({{"navit:do_draw", lvl_debug}}); });
        QCOMPARE(messages.size(), 1);
        QVERIFY(messages[0].contains("navit:do_draw"));
    }

    void measuresTime() {
        QVERIFY(logged([] { const ScopedTimer timer("nothing"); }).isEmpty());
        NavitLogging::setLevels({{"navit.profile", lvl_debug}});
        const QStringList messages = logged([] {
            const ScopedTimer timer("sleep");
            QTest::qSleep(20);
        });
        QCOMPARE(messages.size(), 1);
        const QRegularExpressionMatch match =
            QRegularExpression("^navit.profile sleep: ([0-9.]+) ms$").match(messages[0]);
        QVERIFY2(match.hasMatch(), qPrintable(messages[0]));
        QVERIFY(match.captured(1).toDouble() >= 15);
    }

    void usesLevelsOfConfiguration() {
        QFile original(NAVIT_TEST_CONFIG_DIR "/navit.json");
        QVERIFY(original.open(QIODevice::ReadOnly));
        QJsonObject json = QJsonDocument::fromJson(original.readAll()).object();
        json["debug"] = QJsonDocument::fromJson(R"([
            {"name": "navit", "dbg_level": "error"}, {"name": "navit.vehicle", "level": 3},
            {"name": "segv", "level": 1}, {"name": "timestamps", "level": "0"}, {"name": "map", "dbg_level": "loud"}])")
                            .array();
        QTemporaryDir directory;
        QFile file(directory.filePath("navit.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(json).toJson());
        file.close();
        NavitConfig config;
        QString error;
        QVERIFY2(ConfigLoader::loadNavit(file.fileName(), config, &error), qPrintable(error));
        const QStringList messages = logged([&] { NavitLogging::setLevels(PluginLoader::debugLevels(config.debug)); });
        QCOMPARE(messages.size(), 1);
        QVERIFY(messages[0].contains("loud"));
        QVERIFY(!lcMap().isWarningEnabled());
        QVERIFY(lcVehicle().isDebugEnabled());
    }

    void writesLogFile() {
        QTemporaryDir directory;
        const QString path = directory.filePath(QStringLiteral("navit log \u00e9.txt"));
        QVERIFY(NavitLogging::setLogFile(path));
        logged([] {}); /* installs the handler again */
        qCWarning(lcMap) << "first message";
        qCDebug(lcMap) << "hidden message";
        QVERIFY(NavitLogging::setLogFile(QString()));
        qCWarning(lcMap) << "last message";
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray text = file.readAll();
        QVERIFY(text.contains("navit.map") && text.contains("first message"));
        QVERIFY(!text.contains("hidden message") && !text.contains("last message"));

        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("Can't write to the log file"));
        QVERIFY(!NavitLogging::setLogFile(directory.filePath("missing/file.txt")));
    }

    void environmentHasPriority() {
        QTemporaryDir directory;
        const QString path = directory.filePath("log.txt");
        const QByteArray normal = start_child("log");
        QVERIFY2(normal.contains("error of core"), normal);
        QVERIFY2(!normal.contains("debug of"), normal);
        const QByteArray output =
            start_child("log", {{"QT_LOGGING_RULES", "navit.*.debug=true"}, {"NAVIT_LOGFILE", path}});
        QVERIFY2(output.contains("debug of core") && output.contains("debug of map"), output);
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(file.readAll().contains("debug of map"));
    }

    void logsCrashes_data() {
        QTest::addColumn<QByteArray>("action");
        QTest::newRow("crash") << QByteArray("crash");
        QTest::newRow("fatal") << QByteArray("fatal");
    }
    void logsCrashes() {
        QFETCH(QByteArray, action);
        QTemporaryDir directory;
        const QString path = directory.filePath("log.txt");
        const QByteArray output = start_child(action, {{"NAVIT_LOGFILE", path}});
        QVERIFY2(!output.startsWith("exit 0\n"), output);
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray text = file.readAll();
        QVERIFY2(text.contains("Navit crashed") || text.contains("Navit was aborted"), text);
        /* the function that crashed is in this program */
        QVERIFY2(text.contains("test_logging"), text);
        QVERIFY2(output.contains("test_logging"), output);
        if (action == "fatal") QVERIFY2(text.contains("fatal error"), text);
    }
};

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    if (const QByteArray action = qgetenv("NAVIT_TEST_CHILD"); !action.isEmpty()) return run_child(action);
    TestLogging test;
    return QTest::qExec(&test, argc, argv);
}
#include "testLogging.moc"
