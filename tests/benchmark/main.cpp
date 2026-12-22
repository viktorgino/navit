#include "benchmark.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <vector>

#include <QCommandLineParser>
#include <QDateTime>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSysInfo>

#include "allocations.h"

QJsonObject Benchmark::measure(int count, const std::function<void(int)> &step) {
    using Clock = std::chrono::steady_clock;
    std::vector<double> times;
    times.reserve(count);
    const bool counting = Allocations::start();
    for (int i = 0; i < count; i++) {
        const Clock::time_point start = Clock::now();
        step(i);
        times.push_back(std::chrono::duration<double, std::micro>(Clock::now() - start).count());
    }
    const Allocations::Count allocated = Allocations::stop();
    std::sort(times.begin(), times.end());

    QJsonObject ret{{"count", count}, {"median_us", times[times.size() / 2]}, {"max_us", times.back()}};
    if (counting) {
        ret["allocations"] = static_cast<double>(allocated.calls) / count;
        ret["allocated_bytes"] = static_cast<double>(allocated.bytes) / count;
    }
    return ret;
}

int main(int argc, char **argv) {
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);

    QCommandLineParser parser;
    parser.setApplicationDescription("Measures how long some parts of Navit take");
    parser.addHelpOption();
    const QCommandLineOption output("output", "Write the results to a file instead of the standard output", "file");
    const QCommandLineOption filter(
        "filter", "Only run the cases whose name matches a regular expression", "expression");
    const QCommandLineOption quick("quick", "Only check that all cases work, the results don't mean anything");
    const QCommandLineOption list("list", "Show the names of the cases");
    parser.addOptions({output, filter, quick, list});
    parser.process(app);

    std::vector<Benchmark::Case> cases = Benchmark::gps_fix_cases();
    for (Benchmark::Case &c : Benchmark::route_cases()) cases.push_back(std::move(c));
    const QRegularExpression expression(parser.value(filter));
    std::erase_if(cases, [&](const Benchmark::Case &c) { return !expression.match(c.name).hasMatch(); });
    if (!expression.isValid() || cases.empty()) {
        std::fprintf(stderr, "No case matches the filter\n");
        return 1;
    }
    if (parser.isSet(list)) {
        for (const Benchmark::Case &c : cases) std::puts(qPrintable(c.name));
        return 0;
    }

    QJsonArray results;
    for (const Benchmark::Case &c : cases) {
        QJsonObject result = c.run(parser.isSet(quick));
        if (result.isEmpty()) {
            std::fprintf(stderr, "%s has failed\n", qPrintable(c.name));
            return 1;
        }
        result["name"] = c.name;
        std::fprintf(stderr, "%s\n", QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
        results.append(result);
    }

    const QJsonObject report{
        {"date", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
        {"build", NAVIT_BENCHMARK_BUILD_TYPE},
        {"system", QSysInfo::prettyProductName()},
        {"architecture", QSysInfo::currentCpuArchitecture()},
        {"qt", qVersion()},
        {"quick", parser.isSet(quick)},
        {"results", results}};
    QFile file(parser.value(output));
    const bool opened =
        parser.isSet(output) ? file.open(QIODevice::WriteOnly) : file.open(stdout, QIODevice::WriteOnly);
    if (!opened || file.write(QJsonDocument(report).toJson()) < 0 || !file.flush()) {
        std::fprintf(stderr, "Can't write the results: %s\n", qPrintable(file.errorString()));
        return 1;
    }
    return 0;
}
