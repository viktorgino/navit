#include <QCommandLineParser>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTextStream>
#include <QTimer>
#include <algorithm>
#include <cstdio>
#include <map>
#include <optional>
#include <ranges>
#include <unordered_map>
#include <vector>

#include "core/place_questions.h"
#include "core/region_package.h"
#include "core/search_service.h"
#include "core/text_normaliser.h"
#include "core/text_search.h"
#include "core/vocabulary.h"
#include "map/package/package_index.h"
#include "slow_disk.h"

/* it has macros with the names of some variables, like "near" */
#ifdef Q_OS_WIN
#include <windows.h>

#include <psapi.h>
#endif

/** @brief Passes everything on to the index of the package, and remembers what the tool wants to know */
class ObservedIndex : public PlaceIndex {
   public:
    explicit ObservedIndex(const QString &path) : m_index(path) {}

    /* only read while no search is running */
    mutable int questions = 0;
    /** All names of the rows that were found, a result has only two of them */
    mutable std::unordered_map<qint64, QStringList> names;
    /** Since the program started, when the last search began to work: the one before has stopped then */
    mutable std::atomic<qint64> started = 0;
    static qint64 now() { return SearchStop::Clock::now().time_since_epoch() / std::chrono::microseconds(1); }

    Rows find(const Query &query, const SearchStop &stop) const override { return keep(m_index.find(query, stop)); }
    Rows nearest(const Nearest &query, const SearchStop &stop) const override {
        return keep(m_index.nearest(query, stop));
    }
    Spots along(const Along &query, const SearchStop &stop) const override { return m_index.along(query, stop); }
    Rows rows(std::span<const qint64> ids, const SearchStop &stop) const override {
        return keep(m_index.rows(ids, stop));
    }
    Rows streetsAround(const GeoCoord &center, double distance, const SearchStop &stop) const override {
        return keep(m_index.streetsAround(center, distance, stop));
    }
    std::vector<House> houses(std::span<const qint64> streets, const SearchStop &stop) const override {
        questions++;
        return m_index.houses(streets, stop);
    }
    std::optional<Postcode> postcode(const QString &code, int length, const SearchStop &stop) const override {
        questions++;
        return m_index.postcode(code, length, stop);
    }
    std::vector<Detail> details(std::span<const qint64> pois, const SearchStop &stop) const override {
        return m_index.details(pois, stop);
    }
    bool vocabulary(const std::function<void(QStringView, int)> &found, const SearchStop &stop) const override {
        return m_index.vocabulary(found, stop);
    }
    bool has(const QStringList &tags) const override { return m_index.has(tags); }
    bool failed() const override { return m_index.failed(); }
    void open(const SearchStop &stop) const override {
        started = now();
        m_index.open(stop);
    }
    void readAhead(const SearchStop &stop) const override { m_index.readAhead(stop); }
    void rate(bool is_fast) const override { m_index.rate(is_fast); }

   private:
    PackageIndex m_index;

    Rows keep(Rows rows) const {
        questions++;
        for (const Row &row : rows.rows) names[row.id] = row.names + QStringList{row.brand};
        return rows;
    }
};

class ObservedMap : public MapDriver {
   public:
    explicit ObservedMap(const QString &path) : index(path) {}
    ObservedIndex index;

    bool supports(MapUse use) const override { return use == MapUse::Search; }
    std::unique_ptr<ItemReader> read(const std::optional<MapSelection> &) const override { return nullptr; }
    const PlaceIndex *placeIndex() const override { return &index; }
};

/** To compare names. "B&Q" can also be written with a word. */
static QString words_of(QString name) {
    return normalised_words(name.replace(u'&', QStringLiteral(" and "))).join(u' ');
}

/** @brief A line of a file: what somebody types, and what he wants */
struct Task {
    QString id;  /**< Tells which one it is without its text */
    QString set; /**< Which searches belong together */
    QString group;
    QString text;
    GeoCoord vehicle;
    QString want;            /**< `place`, `street`, `house`, `poi`, `postcode`, `coordinate`, `category` or `any` */
    QString category;        /**< For `category`: its id */
    QStringList names;       /**< Any of them, normalised. For a house with its number. */
    QRegularExpression name; /**< Instead of the #names, for the normalised name */
    GeoCoord position;
    double distance = 0; /**< How far away from the #position it may be, in meters */
    QStringList tags;    /**< Any of them, all if there are none */

    bool hasTypingError() const { return group.contains(QLatin1String("typo")); }
    static std::optional<Task> read(const QString &line, const QString &file, int number);
    bool isRight(const FoundPlace &place, const QStringList &all_names, const SearchWords &words) const;
};

static GeoCoord position_from(const QString &lat, const QString &lng) {
    return {.lat = lat.toDouble(), .lng = lng.toDouble()};
}
/** The files have some of the names that the prototype had */
static QString category_from(const QString &name) {
    if (name == QLatin1String("atm")) return QStringLiteral("cash_machine");
    if (name == QLatin1String("station")) return QStringLiteral("train_station");
    return name;
}

/** Both formats are described in tests/data/README.md. @return Nothing if it isn't a search */
std::optional<Task> Task::read(const QString &line, const QString &file, int number) {
    if (line.isEmpty() || line.startsWith(u'#') || line.startsWith(QLatin1String("id\t"))) return std::nullopt;
    Task ret;
    if (const QStringList parts = line.split(u'\t'); parts.size() >= 12) {
        ret.id = parts[0];
        /* the ones that were written after the logic of the search was finished */
        ret.set = parts[1] == QLatin1String("second") ? parts[1] : QStringLiteral("first");
        ret.group = parts[2];
        ret.text = parts[3];
        ret.vehicle = position_from(parts[4], parts[5]);
        ret.want = parts[6];
        if (ret.want == QLatin1String("category")) ret.category = category_from(parts[7]);
        for (const QString &name : parts[7].split(u'|')) ret.names += words_of(name);
        ret.position = position_from(parts[8], parts[9]);
        ret.distance = parts[10].toDouble();
        ret.tags = parts[11].split(u'|', Qt::SkipEmptyParts);
        return ret;
    }
    /* the name can have the separator */
    const QStringList parts = line.split(u'|');
    if (parts.size() < 8) {
        std::fprintf(stderr, "%s:%d isn't a search\n", qPrintable(file), number);
        return std::nullopt;
    }
    ret.id = QStringLiteral("line %1").arg(number);
    ret.set = QFileInfo(file).completeBaseName();
    ret.group = parts[0];
    ret.text = parts[1];
    ret.vehicle = position_from(parts[2].section(u',', 0, 0), parts[2].section(u',', 1));
    ret.want = parts[3].section(u':', 0, 0);
    ret.category = category_from(parts[3].section(u':', 1));
    QString name = parts.sliced(4, parts.size() - 7).join(u'|');
    if (name == QLatin1String("*")) name = QStringLiteral(".*");
    ret.name.setPattern(QRegularExpression::anchoredPattern(name));
    ret.position = position_from(parts[parts.size() - 3], parts[parts.size() - 2]);
    ret.distance = parts.last().toDouble();
    return ret;
}

static QString kind_of(const FoundPlace &place) {
    switch (place.kind) {
        case FoundPlace::Kind::Town:
            return QStringLiteral("place");
        case FoundPlace::Kind::Street:
            return QStringLiteral("street");
        case FoundPlace::Kind::House:
            return QStringLiteral("house");
        case FoundPlace::Kind::Postcode:
            return QStringLiteral("postcode");
        case FoundPlace::Kind::Poi:
            return QStringLiteral("poi");
        case FoundPlace::Kind::Coordinates:
            return QStringLiteral("coordinate");
        case FoundPlace::Kind::Saved:
            break;
    }
    return QStringLiteral("saved");
}

bool Task::isRight(const FoundPlace &place, const QStringList &all_names, const SearchWords &words) const {
    if (meters_between(position, place.position) > distance) return false;
    if (!tags.isEmpty() && !tags.contains(place.tag)) return false;
    const QString kind = kind_of(place);
    if (want == QLatin1String("coordinate") || want == QLatin1String("postcode")) return kind == want;
    if (!category.isEmpty()) {
        const SearchCategory *wanted = words.category(category);
        return kind == QLatin1String("poi") && wanted && wanted->tags.contains(place.tag);
    }
    if (want != QLatin1String("any") && want != kind) return false;
    return std::ranges::any_of(QStringList{place.name, place.other_name} + all_names, [&](const QString &one) {
        if (one.isEmpty()) return false;
        if (names.isEmpty()) return name.match(words_of(one)).hasMatch();
        if (want != QLatin1String("house")) return names.contains(words_of(one));
        const QString house = words_of(one + u' ' + place.address.house_number.section(u'-', 0, 0)).remove(u' ');
        return std::ranges::any_of(names, [&](QString wanted) { return wanted.remove(u' ') == house; });
    });
}

/** Everything that the user would see of the first ones. Not the numbers of the rows, each package has its own. */
static void write_results(QIODevice &file, const Task &task, const PlaceResults &results) {
    constexpr std::size_t count = 10;
    QTextStream stream(&file);
    stream << task.id << '\t' << task.text << '\t' << results.corrected_text << '\t'
           << (results.category ? results.category->ids.join(u',') + u' ' + results.category->place : QString())
           << '\n';
    for (const FoundPlace &place : results.places | std::views::take(count)) {
        stream << '\t'
               << QStringList{kind_of(place), place.name,    place.address.house_number, place.missing_number,
                              place.tag,      place.context, place.address.street}
                      .join(u'|')
               << '|' << QString::number(place.position.lat, 'f', 5) << ','
               << QString::number(place.position.lng, 'f', 5) << '\n';
    }
}

/** @brief How many of some searches were right */
struct Score {
    int count = 0, first = 0, first_three = 0, first_ten = 0;

    /** @param place From 0 on, nothing if it isn't in the list */
    void add(std::optional<std::size_t> place) {
        count++;
        first += place && *place < 1;
        first_three += place && *place < 3;
        first_ten += place && *place < 10;
    }
    double percent(int right) const { return count ? 100. * right / count : 100; }
    void print(const QString &name) const {
        std::printf(
            "%-34s %5d  %5d %5.1f %%  %5d %5.1f %%  %5d %5.1f %%\n", qPrintable(name), count, first, percent(first),
            first_three, percent(first_three), first_ten, percent(first_ten));
    }
};

static void print_times(const char *name, std::vector<double> values) {
    if (values.empty()) return;
    std::ranges::sort(values);
    const auto at = [&](std::size_t percent) {
        return values[std::min(values.size() * percent / 100, values.size() - 1)];
    };
    std::printf("%-34s %8.1f  %8.1f  %8.1f\n", name, at(50), at(95), values.back());
}

/** Of this process in MB, only known on Windows */
static double memory() {
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS_EX info{};
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&info), sizeof(info));
    return static_cast<double>(info.PrivateUsage) / 1e6;
#else
    return 0;
#endif
}

/** @brief The maps with the service that searches in them, like the program has them */
class Program {
   public:
    using Packages = std::vector<std::shared_ptr<const RegionPackage>>;

    explicit Program(Packages packages) : m_packages(std::move(packages)) {
        QObject::connect(&m_service, &SearchService::placesFound, [this](const PlaceResults &results) {
            m_results = results;
            m_elapsed = static_cast<double>(m_timer.nsecsElapsed()) / 1e6;
            m_answers++;
        });
        QObject::connect(&m_service, &SearchService::finished, &m_loop, &QEventLoop::quit);
        openMaps();
    }

    /** Close the maps and forget what is in the memory */
    void openMaps() {
        SlowDisk::forget();
        m_drivers.clear();
        m_maps.clear();
        for (const auto &package : m_packages) {
            const QString &path = package->search->path;
            m_drivers.push_back(std::make_shared<ObservedMap>(path));
            m_maps.emplace_back(
                m_drivers.back(), MapOptions{.type = QStringLiteral("package"), .path = QFileInfo(path).path()},
                package);
        }
    }
    /** @return How long it took, in ms */
    double prepare() {
        m_timer.start();
        m_service.prepareText(m_maps);
        m_loop.exec();
        return static_cast<double>(m_timer.nsecsElapsed()) / 1e6;
    }
    const PlaceResults &search(const TextRequest &request) {
        for (const auto &driver : m_drivers) {
            driver->index.questions = 0;
            driver->index.names.clear();
        }
        begin(request);
        m_loop.exec();
        return m_results;
    }
    /** Don't wait for the results, see answers() */
    void begin(const TextRequest &request) {
        m_timer.start();
        m_service.searchText(m_maps, request);
    }
    /** From the call to the signal, in ms */
    double elapsed() const { return m_elapsed; }
    int answers() const { return m_answers; }
    bool isRunning() const { return m_service.isRunning(); }
    const std::vector<std::shared_ptr<ObservedMap>> &drivers() const { return m_drivers; }
    std::span<const Map> maps() const { return m_maps; }
    /** Of the last search, in all maps */
    int questions() const {
        int ret = 0;
        for (const auto &driver : m_drivers) ret += driver->index.questions;
        return ret;
    }
    /** When the first one of the maps was asked, see ObservedIndex::started */
    qint64 started() const { return m_drivers.front()->index.started; }
    /** All names of a place that was found by the last search */
    QStringList namesOf(const FoundPlace &place) const {
        for (const auto &driver : m_drivers) {
            const auto found = driver->index.names.find(place.ref.row);
            if (driver->id() == place.ref.map && found != driver->index.names.end()) return found->second;
        }
        return {};
    }

   private:
    const Packages m_packages;
    std::vector<std::shared_ptr<ObservedMap>> m_drivers;
    std::vector<Map> m_maps;
    PlaceResults m_results;
    QElapsedTimer m_timer;
    double m_elapsed = 0;
    int m_answers = 0;
    QEventLoop m_loop;
    SearchService m_service;
};

/** @brief What the user sees while he types the texts of some searches, see type_slowly() */
struct Letters {
    int texts = 0, count = 0, empty = 0, corrected = 0, shortened = 0, right = 0, lost = 0, late = 0;

    void print(const QString &name) const {
        const double all = std::max(count, 1);
        std::printf(
            "%-34s %5d  %6d  %7.1f %%  %7.1f %%  %7.1f %%  %7.1f %%  %6d  %6.1f\n", qPrintable(name), texts, count,
            100 * right / all, 100 * corrected / all, 100 * shortened / all, 100 * empty / all, lost,
            static_cast<double>(late) / std::max(texts, 1));
    }
};
/** Types all texts letter by letter, and waits for the results of each one. A text without a typing error should never
 * be corrected on the way. */
static void type_slowly(Program &program, const std::vector<Task> &tasks, const SearchWords &words, bool shows_texts) {
    std::map<QString, Letters> sets;
    for (const Task &task : tasks) {
        Letters &letters =
            sets[task.set + (task.hasTypingError() ? ", with a typing error" : ", without a typing error")];
        letters.texts++;
        bool was_right = false;
        qsizetype first = task.text.size() + 1;
        for (qsizetype size = 1; size <= task.text.size(); size++) {
            const PlaceResults &results = program.search({.text = task.text.first(size), .center = task.vehicle});
            const auto best = results.places | std::views::take(3);
            const bool is_right = std::ranges::any_of(
                best, [&](const FoundPlace &place) { return task.isRight(place, program.namesOf(place), words); });
            const bool is_changed = !results.corrected_text.isEmpty();
            letters.count++;
            letters.right += is_right;
            letters.lost += was_right && !is_right;
            letters.empty += results.places.empty();
            letters.corrected += is_changed && !results.leaves_words_out;
            letters.shortened += results.leaves_words_out;
            if (is_right) first = std::min(first, size);
            was_right = is_right;
            if (shows_texts && is_changed && !results.leaves_words_out)
                std::printf(
                    "%s \"%s\" is searched as \"%s\"\n",
                    is_right ? "right:" : "wrong:", qPrintable(task.text.first(size)),
                    qPrintable(results.corrected_text));
        }
        letters.late += static_cast<int>(first);
    }
    std::printf(
        "\nEvery letter\n%-34s %5s  %6s  %9s  %9s  %9s  %9s  %6s  %6s\n", "", "texts", "letters", "right", "corrected",
        "a part", "nothing", "lost", "after");
    for (const auto &[name, letters] : sets) letters.print(name);
}

/** Types some of the texts letter by letter */
static void type_texts(Program &program, const std::vector<Task> &tasks, int count, int pause) {
    int letters = 0, answered = 0;
    std::vector<double> times, last_times, stops;
    const std::size_t step = std::max<std::size_t>(tasks.size() / static_cast<std::size_t>(count), 1);
    for (std::size_t i = 0; i < tasks.size(); i += step) {
        const QString &text = tasks[i].text;
        for (qsizetype size = 1; size <= text.size(); size++) {
            const bool was_running = program.isRunning();
            const int before = program.answers();
            const qint64 start = ObservedIndex::now();
            program.begin({.text = text.first(size), .center = tasks[i].vehicle});
            QEventLoop loop;
            QTimer::singleShot(pause, Qt::PreciseTimer, &loop, &QEventLoop::quit);
            loop.exec();
            if (size == text.size()) {
                while (program.isRunning()) QCoreApplication::processEvents(QEventLoop::WaitForMoreEvents, 1);
                last_times.push_back(program.elapsed());
            }
            letters++;
            if (program.answers() > before) {
                answered++;
                times.push_back(program.elapsed());
            }
            const qint64 stopped = program.started();
            if (was_running && stopped >= start) stops.push_back(static_cast<double>(stopped - start) / 1e3);
        }
    }
    std::printf("\n%d letters with %d ms between them: %d had results before the next one\n", letters, pause, answered);
    std::printf("%-34s %8s  %8s  %8s\n", "ms", "median", "95 %", "worst");
    print_times("From a letter to its results", times);
    print_times("The same for the last letter", last_times);
    print_times("Until the last search had stopped", stops);
    std::printf("%zu searches were replaced while they were running\n", stops.size());
}

/**
 * Measures how many searches of a list have the right result, and how long they take. The logic of the search is only
 * as good as this says, so run it after each change, and for each region with a new kind of address.
 */
int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    parser.setApplicationDescription(
        "Measures how many searches have the right result among the first ones in a map package, and how long they "
        "take.");
    parser.addHelpOption();
    parser.addOptions({
        {"package", "The folder of a map package. There can be several ones.", "folder"},
        {"results", "Write the first results of each search to this file, to compare them with others.", "file"},
        {"show-texts", "Also show the texts and the results of the searches that are wrong."},
        {"minimum", "Fail if fewer searches without a typing error are right.", "percent", "0"},
        {"exact", "Don't correct typing errors, and don't leave out words of the text."},
        {"time-limit", "For each search, otherwise the one of the program.", "ms"},
        {"cold", "Forget what is in the memory before each search, and don't prepare it."},
        {"read-delay", "Simulate a disk that needs this time for each access, and reads 20 MB/s.", "us", "0"},
        {"typing", "Also type so many of the texts letter by letter.", "number", "0"},
        {"pause", "Between two letters.", "ms", "120"},
        {"every-letter", "Also show what is found while the texts are typed: how often it is right or corrected."},
    });
    parser.addPositionalArgument("files", "Lists of searches, like tests/data/search/queries.tsv.", "files...");
    parser.process(app);
    if (!parser.isSet("package") || parser.positionalArguments().isEmpty()) parser.showHelp(1);

    Program::Packages packages;
    for (const QString &folder : parser.values("package")) {
        const RegionPackageResult package =
            RegionPackage::open(folder, {.navit = {9999}, .normaliser = normaliser_version});
        if (!package.package || !package.package->search) {
            std::fprintf(
                stderr, "The package has no index: %s\n",
                qPrintable(package.package ? package.package->problem : package.error));
            return 1;
        }
        packages.push_back(package.package);
    }
    QFile results_file(parser.value("results"));
    if (parser.isSet("results") && !results_file.open(QIODevice::WriteOnly)) {
        std::fprintf(stderr, "%s: %s\n", qPrintable(results_file.fileName()), qPrintable(results_file.errorString()));
        return 1;
    }
    std::vector<Task> tasks;
    for (const QString &path : parser.positionalArguments()) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            std::fprintf(stderr, "%s: %s\n", qPrintable(path), qPrintable(file.errorString()));
            return 1;
        }
        QTextStream lines(&file);
        for (int number = 1; !lines.atEnd(); number++) {
            if (auto task = Task::read(lines.readLine(), path, number)) tasks.push_back(std::move(*task));
        }
    }

    SlowDisk::install();
    SlowDisk::set(std::chrono::microseconds(parser.value("read-delay").toInt()));
    const bool is_cold = parser.isSet("cold");
    const double memory_before = memory();
    Program program(std::move(packages));
    TextSearch text_search;
    const std::shared_ptr<const SearchWords> words = text_search.words(program.maps());
    if (!is_cold) {
        const double time = program.prepare();
        std::printf("Prepared in %.1f ms, %.1f MB were read\n", time, double(SlowDisk::blocks()) * 4096 / 1e6);
    }

    for (const auto &driver : program.drivers()) {
        QElapsedTimer timer;
        timer.start();
        const auto vocabulary = Vocabulary::read(driver->index, SearchStop());
        const double time = static_cast<double>(timer.nsecsElapsed()) / 1e6;
        if (vocabulary)
            std::printf(
                "%zu words were read in %.1f ms, they need %.2f MB\n", vocabulary->size(), time,
                static_cast<double>(vocabulary->memory()) / 1e6);
    }

    std::map<QString, Score> groups, sets;
    Score all;
    std::vector<double> times, questions, blocks;
    int incomplete = 0;
    std::printf("The words are the ones of %s\n\n", qPrintable(words->languages.join(QStringLiteral(", "))));
    for (const Task &task : tasks) {
        if (is_cold) program.openMaps();
        TextRequest request{.text = task.text, .center = task.vehicle, .exact = parser.isSet("exact")};
        if (parser.isSet("time-limit"))
            request.time_limit = std::chrono::milliseconds(parser.value("time-limit").toInt());
        const PlaceResults &results = program.search(request);
        times.push_back(program.elapsed());
        questions.push_back(program.questions());
        if (is_cold) blocks.push_back(static_cast<double>(SlowDisk::blocks()));
        incomplete += !results.is_complete;
        if (!results.failed.isEmpty()) {
            std::fprintf(stderr, "The index can't be read\n");
            return 1;
        }

        if (results_file.isOpen()) write_results(results_file, task, results);

        const auto right = std::ranges::find_if(results.places, [&](const FoundPlace &place) {
            return task.isRight(place, program.namesOf(place), *words);
        });
        std::optional<std::size_t> place;
        if (right != results.places.end()) place = static_cast<std::size_t>(right - results.places.begin());
        /* some of a list are for things that the map must not have */
        if (task.want == QLatin1String("none") && results.places.empty()) place = 0;
        all.add(place);
        groups[task.group].add(place);
        sets[task.set + (task.hasTypingError() ? ", with a typing error" : ", without a typing error")].add(place);
        if (place && *place < 3) continue;
        std::printf(
            "wrong: %s, %s, %s", qPrintable(task.id), qPrintable(task.group),
            place ? qPrintable(QStringLiteral("place %1").arg(*place + 1)) : "not in the list");
        if (parser.isSet("show-texts")) {
            std::printf(": \"%s\"", qPrintable(task.text));
            if (!results.corrected_text.isEmpty())
                std::printf(
                    ", %s: \"%s\"", results.leaves_words_out ? "only a part" : "corrected",
                    qPrintable(results.corrected_text));
            for (const FoundPlace &found : results.places | std::views::take(3))
                std::printf(
                    "\n    %s %s %s | %s", qPrintable(kind_of(found)), qPrintable(found.name),
                    qPrintable(found.address.house_number), qPrintable(found.context));
        }
        std::printf("\n");
    }

    std::printf("\n%-34s %5s  %13s  %13s  %13s\n", "", "count", "first", "first three", "first ten");
    for (const auto &[name, score] : groups) score.print(name);
    std::printf("\n");
    for (const auto &[name, score] : sets) score.print(name);
    all.print(QStringLiteral("all"));

    std::printf("\n%-34s %8s  %8s  %8s\n", "", "median", "95 %", "worst");
    print_times("From the call to the signal, ms", times);
    print_times("Questions to the index", questions);
    print_times("Blocks of 4 kB that were read", blocks);
    std::printf("%d searches had not enough time\n", incomplete);
    std::printf(
        "Memory: %.1f MB for SQLite at its highest, %.1f MB more for the program\n",
        static_cast<double>(sqlite3_memory_highwater(0)) / 1e6, memory() - memory_before);

    if (parser.isSet("every-letter")) type_slowly(program, tasks, *words, parser.isSet("show-texts"));
    if (const int count = parser.value("typing").toInt(); count > 0)
        type_texts(program, tasks, count, parser.value("pause").toInt());

    bool is_good = true;
    for (const auto &[name, score] : sets) {
        if (name.endsWith(QLatin1String("without a typing error")))
            is_good = is_good && score.percent(score.first_three) >= parser.value("minimum").toDouble();
    }
    if (!is_good) std::printf("\nFewer than %s %% are right\n", qPrintable(parser.value("minimum")));
    return is_good ? 0 : 2;
}
