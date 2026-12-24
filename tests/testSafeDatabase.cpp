/**
 * @file
 * @brief Opening the search index of a map package, with files that are made by the tests
 *
 * `randomDamage` always reads the same damaged files, NAVIT_TEST_FUZZ_SECONDS and NAVIT_TEST_FUZZ_SEED are the ones of
 * testPmtiles.cpp. `realIndex` reads the file NAVIT_TEST_SEARCH_INDEX, see data/README.md.
 */

#include <QDir>
#include <QElapsedTimer>
#include <QLibrary>
#include <QLoggingCategory>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QTest>

#include <atomic>
#include <mutex>
#include <thread>

#include "map/package/house_list.h"
#include "map/package/safe_database.h"
#include "map/package/search_schema.h"
#include "search_file.h"

using namespace std::chrono_literals;

namespace {

/** Longer than a computer that is busy, or a virtual machine that stands still for a while */
constexpr auto no_limit = 1h;
/** Never ends */
constexpr const char *endless =
    "with recursive n(i) as (select 1 union all select i + 1 from n) select max(i) from n where i < ?1";
constexpr const char *all_tables[] = {"meta",       "kind",     "area", "place",  "street", "street_way",  "house",
                                      "house_cell", "postcode", "poi",  "detail", "name",   "sqlite_stat1"};

std::mutex log_mutex;
QStringList log_messages;

void log(QtMsgType, const QMessageLogContext &context, const QString &message) {
    const std::lock_guard lock(log_mutex);
    if (QByteArrayView(context.category) == "navit.map")
        log_messages += message;
    else
        fprintf(stderr, "%s\n", qPrintable(message));
}

QStringList takeLog() {
    const std::lock_guard lock(log_mutex);
    return std::exchange(log_messages, {});
}

struct Contents {
    int rows = 0;
    int bad_lists = 0;
    int houses = 0;
    bool complete = true;
};

/** Reads everything, in the ways that a search does it */
Contents readAll(SafeDatabase &database, const SafeDatabase::Limits &limits = {}) {
    Contents ret;
    const auto count = [&](SafeDatabase::Query &&query, int columns) {
        while (query.next()) {
            ret.rows++;
            for (int i = 0; i < columns; i++) query.text(i);
        }
        ret.complete = ret.complete && query.isComplete();
    };
    for (const char *table : all_tables)
        count(database.query(("select * from " + std::string(table)).c_str(), {}, limits), 2);
    count(database.query("select term, doc from vocabulary", {}, limits), 2);
    for (const char *words : {"\"neustadt\"", "\"s\"*", "\"sh\"* and \"neu\"*", "\"new\" and \"town\""}) {
        const char *sql =
            "select w.rowid, p.name, d.value from words w left join poi p on p.id = w.rowid >> 2 "
            "left join detail d on d.poi = p.id where words match ?1";
        count(std::move(database.query(sql, {}, limits).bind(1, words)), 3);
    }
    count(
        std::move(database.query("select id from poi where cell between ?1 and ?2 and kind = 2", {}, limits)
                      .bind(1, 3)
                      .bind(2, 90)),
        1);
    auto lists = database.query(
        "select house.street, lat, lng, postcodes, list from house join street on street.id = house.street", {},
        limits);
    while (lists.next()) {
        const auto houses =
            HouseList{
                .street = lists.integer(0),
                .lat = lists.integer(1),
                .lng = lists.integer(2),
                .postcodes = lists.text(3),
                .data = lists.blob(4)}
                .read();
        ret.houses += houses ? static_cast<int>(houses->size()) : 0;
        ret.bad_lists += !houses;
    }
    ret.complete = ret.complete && lists.isComplete();
    return ret;
}

QStringList filesOf(const QString &folder) {
    QStringList ret;
    for (const QFileInfo &file : QDir(folder).entryInfoList(QDir::Files | QDir::Hidden)) {
        QFile content(file.filePath());
        ret += file.fileName() + ' ' +
               (content.open(QIODevice::ReadOnly) ? QString::number(qHash(content.readAll())) : QString("?"));
    }
    return ret;
}

}  // namespace

class TestSafeDatabase : public QObject {
    Q_OBJECT

    QTemporaryDir m_folder;
    QString m_path; /**< Of a file without a mistake, it isn't changed */

    /** @return A copy of the good file */
    QString copy(const QString &name) const {
        const QString ret = m_folder.filePath(name);
        QFile::remove(ret);
        return QFile::copy(m_path, ret) ? ret : QString();
    }
    static std::unique_ptr<SafeDatabase> open(const QString &path) {
        QString error;
        std::unique_ptr<SafeDatabase> ret = SafeDatabase::open(path, error);
        if (ret && error.isEmpty()) return ret;
        qWarning("%s", qPrintable(error));
        return nullptr;
    }
    /** @return Statements that make a full-text index with so many parts */
    static QByteArray wordsInParts(int parts) {
        QByteArray ret =
            "insert into words(words) values('optimize');"
            "insert into words(words, rank) values('automerge', 0), ('crisismerge', 100);";
        for (int i = 1; i < parts; i++)
            ret += "insert into words(rowid, text) values(" + QByteArray::number(100000 + i) + ", 'part');";
        return ret;
    }
    static QString text(SafeDatabase &database, const char *sql) {
        auto query = database.query(sql, {}, {.time = no_limit});
        return query.next() ? query.text(0) : QString("nothing");
    }

   private slots:
    void initTestCase() {
        QLoggingCategory::setFilterRules("navit.map.info=true");
        qInstallMessageHandler(log);
        QVERIFY(m_folder.isValid());
        m_path = m_folder.filePath("good.sqlite");
        SearchFile::write(m_path);
    }
    void init() { takeLog(); }

    void readsEverything() {
        const auto database = open(m_path);
        QVERIFY(database);
        for (const char *table : all_tables) {
            auto query = database->query(("select * from " + std::string(table)).c_str());
            QVERIFY2(query.next(), table);
        }
        const Contents contents = readAll(*database);
        QVERIFY(contents.complete);
        QCOMPARE(contents.bad_lists, 0);
        QCOMPARE(contents.houses, 3);

        auto query = database->query("select id, name, area, postcode from place order by id");
        QVERIFY(query.next());
        QCOMPARE(query.integer(0), 1);
        QCOMPARE(query.text(1), "Neustadt");
        QVERIFY(query.isNull(3));
        QVERIFY(!query.isComplete());
        QVERIFY(query.next());
        QCOMPARE(query.text(3), "12345");
        QVERIFY(!query.next());
        QVERIFY(query.isComplete());
        QVERIFY(!query.next());

        QCOMPARE(text(*database, "select name from street"), "Mühlweg");
        QVERIFY(database->isIntact());
        QVERIFY(!database->failed());
        QCOMPARE(takeLog(), QStringList());
    }

    /** The internal tables of FTS5 are in the list too, so a new version of SQLite could need a change there */
    void knowsItsOwnTables() {
        sqlite3 *handle = nullptr;
        QCOMPARE(sqlite3_open(m_path.toUtf8().constData(), &handle), SQLITE_OK);
        sqlite3_stmt *statement = nullptr;
        const char *sql = "select name, sql from sqlite_schema where name like 'words_%' or name = 'sqlite_stat1'";
        QCOMPARE(sqlite3_prepare_v2(handle, sql, -1, &statement, nullptr), SQLITE_OK);
        int found = 0;
        while (sqlite3_step(statement) == SQLITE_ROW) {
            const std::string name = reinterpret_cast<const char *>(sqlite3_column_text(statement, 0));
            const std::string made = reinterpret_cast<const char *>(sqlite3_column_text(statement, 1));
            for (const SearchSchema::Object &object : SearchSchema::objects)
                found += name == object.name && made == object.sql;
            found += name == SearchSchema::statistics.name && made == SearchSchema::statistics.sql;
        }
        sqlite3_finalize(statement);
        sqlite3_close(handle);
        QCOMPARE(found, 4);
    }

    void vocabulary() {
        const auto database = open(m_path);
        QVERIFY(database);
        auto query = database->query("select term, doc from vocabulary where term >= 'n' and term < 'o'");
        QVERIFY(query.next());
        QCOMPARE(query.text(0), "neustadt");
        QCOMPARE(query.integer(1), 2003);
        QVERIFY(query.next());
        QCOMPARE(query.text(0), "new");
        QVERIFY(!query.next());
        QVERIFY(query.isComplete());
        /* a list can be longer than all other texts */
        for (const std::size_t limit : {std::size_t{1'000}, std::size_t{100'000}}) {
            auto all = database->query("select term, doc from vocabulary", {}, {.text = limit});
            std::size_t size = 0;
            while (all.next()) size += static_cast<std::size_t>(all.text(0).size());
            QCOMPARE(all.isComplete(), limit == 100'000);
            QVERIFY(size < limit + 100);
        }
    }

    void refuses_data() {
        QTest::addColumn<QByteArray>("change");
        QTest::addColumn<QString>("error");
        QTest::addColumn<QString>("detail");
        const QString damaged = "the file is damaged";
        const auto row = [](const char *name, const QByteArray &change, const QString &error, const char *detail) {
            QTest::newRow(name) << change << error << detail;
        };
        const auto edit = [](const QByteArray &change) {
            return "pragma writable_schema=on;" + change + ";pragma writable_schema=reset;";
        };
        const auto replace = [&](const char *table, const char *from, const char *to) {
            return edit(
                "update sqlite_schema set sql=replace(sql,'" + QByteArray(from) + "','" + to + "') where name='" +
                table + "'");
        };
        row("another program", "pragma application_id=1", damaged, "it isn't an index for the search");
        row("no program", "pragma application_id=0", damaged, "it isn't an index for the search");
        row("no version", "pragma user_version=0", "the data is too old for this Navit", "");
        row("older version", "pragma user_version=999", "the data is too old for this Navit", "");
        row("negative version", "pragma user_version=-1", "the data is too old for this Navit", "");
        row("next major version", "pragma user_version=2000", "this version of Navit is too old", "");
        row("highest version", "pragma user_version=2147483647", "this version of Navit is too old", "");
        row("trigger", "create trigger evil after insert on place begin delete from street; end", damaged,
            "unexpected trigger evil");
        row("view", "create view evil as select * from place", damaged, "unexpected view evil");
        row("view instead of a table", "drop table area; create view area as select 1 as id", damaged,
            "unexpected view area");
        row("another full-text index", "create virtual table evil using fts5(text)", damaged, "unexpected table evil");
        row("list of words", "create virtual table evil using fts5vocab(words, row)", damaged, "unexpected table evil");
        row("virtual table that SQLite doesn't have",
            edit("insert into sqlite_schema values('table','evil','evil',0,"
                 "'CREATE VIRTUAL TABLE evil USING zipfile(x)')"),
            damaged, "unexpected table evil");
        row("another table", "create table evil(x)", damaged, "unexpected table evil");
        row("another index", "create index evil on street(name)", damaged, "unexpected index evil");
        row("missing table", "drop table house_cell", damaged, "a table is missing");
        row("missing index", "drop index poi_cell", damaged, "a table is missing");
        row("missing words", "drop table words", damaged, "a table is missing");
        const char *second_index =
            "insert into sqlite_schema select * from sqlite_schema where name='sqlite_autoindex_kind_1'";
        row("second row of an index", edit(second_index), damaged, "unexpected index sqlite_autoindex_kind_1");
        row("second row instead of a table", "drop table name;" + edit(second_index), damaged,
            "unexpected index sqlite_autoindex_kind_1");
        row("another column", "alter table area add column x", damaged, "unexpected table area");
        row("calculated column", "alter table area add column x generated always as (abs(level))", damaged,
            "unexpected table area");
        row("condition", replace("area", "level INTEGER NOT NULL", "level INTEGER NOT NULL CHECK(level > 1)"), damaged,
            "unexpected table area");
        row("comment that hides something", replace("area", "country TEXT", "country TEXT DEFAULT ''--''"), damaged,
            "unexpected table area");
        row("words in one", replace("place", "id INTEGER PRIMARY KEY", "id INTEGERPRIMARY KEY"), damaged,
            "unexpected table place");
        row("another tokenizer", replace("words", "ascii", "porter"), damaged, "unexpected table words");
        row("index for something else", replace("place_cell", "(cell)", "(town)"), damaged,
            "unexpected index place_cell");
        row("statement that isn't SQL", replace("place", "CREATE TABLE", "CREATE TABBLE"), damaged, "malformed");
        row("two tables with one name", edit("insert into sqlite_schema select * from sqlite_schema where name='meta'"),
            damaged, "malformed");
        row("table without a place", edit("update sqlite_schema set rootpage=99999 where name='place'"), damaged,
            "malformed");
        row("old table for the kinds",
            "drop table kind; create table kind(id INTEGER PRIMARY KEY, name TEXT NOT NULL UNIQUE)", damaged,
            "unexpected table kind");
        row("words with an unknown format", "pragma writable_schema=on; update words_config set v=99 where k='version'",
            damaged, "SQL logic error");
        row("words in many parts", wordsInParts(17), damaged, "the list of words has too many parts");
        row("words without a list of the parts", "delete from words_data where id=10", damaged, "");
        row("words with a wrong list of the parts", "update words_data set block=x'0000000081818101' where id=10",
            damaged, "the list of words has no beginning");
        /* a later minor version can have more tables, but only that */
        const QByteArray later = "pragma user_version=1001;";
        row("later, trigger",
            later + "create table more(x); create trigger evil after insert on more begin select 1; end", damaged,
            "unexpected trigger evil");
        row("later, view", later + "create view evil as select 1", damaged, "unexpected view evil");
        row("later, virtual table", later + "create virtual table evil using fts5(text)", damaged,
            "unexpected table evil");
        row("later, index of a known table", later + "create index evil on street(name)", damaged,
            "unexpected index evil");
        row("later, trigger that says it is a table",
            later + edit("insert into sqlite_schema values('table','evil','evil',0,"
                         "'CREATE TRIGGER evil AFTER INSERT ON meta BEGIN SELECT 1; END')"),
            damaged, "");
        row("later, index that hides its table",
            later + "create table more(x); create index evil on street(name);" +
                edit("update sqlite_schema set tbl_name='more' where name='evil'"),
            damaged, "");
        row("later, table of SQLite", later + "create table more(id integer primary key autoincrement)", damaged,
            "unexpected table sqlite_sequence");
        row("later, line break in the name", later + "create table \"a\nb\"(x)", damaged, "unexpected table a b");
    }
    void refuses() {
        QFETCH(QByteArray, change);
        QFETCH(QString, error);
        QFETCH(QString, detail);
        const QString path = copy("refused.sqlite");
        SearchFile::run(path, change);
        QString message;
        QVERIFY(!SafeDatabase::open(path, message));
        QCOMPARE(message, error);
        const QStringList messages = takeLog();
        QCOMPARE(messages.size(), error == "the file is damaged" ? 1 : 0);
        if (!messages.isEmpty()) QVERIFY2(messages[0].contains(detail), qPrintable(messages[0]));
    }

    /** A later minor version can have more tables, and the statements can look different */
    void acceptsSmallDifferences() {
        const QString path = copy("later.sqlite");
        SearchFile::run(
            path,
            "pragma user_version=1007; create table more(a, b unique); create index more_a on more(a);"
            "create unique index \"more_b\" on more(b); create table bare(k primary key) without rowid;"
            "pragma writable_schema=on; update sqlite_schema set sql='CREATE TABLE  area ( id INTEGER /* a */ PRIMARY\n"
            "\tKEY,name TEXT NOT NULL,level INTEGER--'' b\nNOT NULL , parent INTEGER, country TEXT )' where "
            "name='area';"
            "update sqlite_schema set sql='CREATE UNIQUE INDEX more_b ON more(b)' where name='more_b';"
            "drop table sqlite_stat1;");
        const auto database = open(path);
        QVERIFY2(database, qPrintable(takeLog().join('\n')));
        QCOMPARE(text(*database, "select name from area"), "Testland");
        QVERIFY(database->isIntact());
    }

    void wordsInSomeParts() {
        const QString path = copy("parts.sqlite");
        SearchFile::run(path, wordsInParts(16));
        const auto database = open(path);
        QVERIFY2(database, qPrintable(takeLog().join('\n')));
        auto query = database->query("select rowid from words where words match ?1");
        query.bind(1, "\"part\"");
        int count = 0;
        while (query.next()) count++;
        QVERIFY(query.isComplete());
        QCOMPARE(count, 15);
    }

    void notAnIndex_data() {
        QTest::addColumn<QByteArray>("data");
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("one byte") << QByteArray("S");
        QTest::newRow("only the beginning") << QByteArray("SQLite format 3\0", 16);
        QTest::newRow("zeros") << QByteArray(8192, 0);
        QTest::newRow("text") << QByteArray("This is no database. ").repeated(500);
        QTest::newRow("beginning and then something else")
            << QByteArray("SQLite format 3\0", 16) + QByteArray(100, 's').repeated(100);
    }
    void notAnIndex() {
        QFETCH(QByteArray, data);
        const QString path = m_folder.filePath("something.sqlite");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(data), data.size());
        file.close();
        QString error;
        QVERIFY(!SafeDatabase::open(path, error));
        QCOMPARE(error, "the file is damaged");
        QCOMPARE(takeLog().size(), 1);
        QCOMPARE(QFileInfo(path).size(), data.size());
    }

    void noFile() {
        for (const QString &path : {m_folder.filePath("missing.sqlite"), m_folder.path(), QString()}) {
            QString error;
            QVERIFY(!SafeDatabase::open(path, error));
            QCOMPARE(error, "the file is missing");
        }
        QVERIFY(!QFileInfo::exists(m_folder.filePath("missing.sqlite")));
    }

    void cutFile() {
        const qint64 size = QFileInfo(m_path).size();
        for (const qint64 rest : {qint64(100), qint64(4096), qint64(5000), size / 2, size - 4096, size - 1}) {
            const QString path = copy("cut.sqlite");
            QVERIFY(QFile::resize(path, rest));
            QString error;
            QVERIFY2(!SafeDatabase::open(path, error), qPrintable(QString::number(rest)));
            QCOMPARE(error, "the file is damaged");
        }
    }

    void path_data() {
        QTest::addColumn<QString>("name");
        for (const char *name :
             {"with space", "ünïcödé", "Łódź 東京 Ελλάδα", "what?", "a?mode=rwc&immutable=0", "#hash", "100%", "%41%00",
              "a&b=c;d+e", "it's", "C:drive"})
            QTest::newRow(name) << QString::fromUtf8(name);
    }
    void path() {
        QFETCH(QString, name);
#ifdef Q_OS_WIN
        if (name.contains(QRegularExpression("[?:]"))) QSKIP("Windows has no such names");
#endif
        const QString folder = m_folder.filePath("paths/" + name);
        QVERIFY(QDir().mkpath(folder));
        const QString path = folder + '/' + name + ".sqlite";
        QVERIFY(QFile::copy(m_path, path));
        const auto database = open(path);
        QVERIFY2(database, qPrintable(takeLog().join('\n')));
        QCOMPARE(text(*database, "select name from area"), "Testland");
        QCOMPARE(QDir(folder).entryList(QDir::Files).size(), 1);
        /* the others are relative or have backslashes */
        QVERIFY(open(QDir().relativeFilePath(path)));
        QVERIFY(open(QDir::toNativeSeparators(path)));
    }

    /** Other programs would add what is in these files, or undo a change with them */
    void filesBeside_data() {
        QTest::addColumn<QByteArray>("change");
        QTest::addColumn<QString>("file");
        QTest::newRow("WAL") << QByteArray("pragma journal_mode=wal; update area set name='Changed';") << "-wal";
        QTest::newRow("journal")
            << QByteArray("pragma cache_size=1; begin; update area set name='Changed'; delete from detail;")
            << "-journal";
    }
    void filesBeside() {
        QFETCH(QByteArray, change);
        QFETCH(QString, file);
        const QString path = copy("writing.sqlite");
        sqlite3 *writer = nullptr;
        QCOMPARE(sqlite3_open(path.toUtf8().constData(), &writer), SQLITE_OK);
        QCOMPARE(sqlite3_exec(writer, change.constData(), nullptr, nullptr, nullptr), SQLITE_OK);
        /* as if the program had crashed now */
        const QString folder = m_folder.filePath("crashed" + file);
        QVERIFY(QDir().mkpath(folder));
        for (const QString &end : {QString(), QString("-wal"), QString("-shm"), QString("-journal")}) {
            if (QFile::exists(path + end)) QFile::copy(path + end, folder + "/search.sqlite" + end);
        }
        sqlite3_close(writer);
        QVERIFY(QFileInfo(folder + "/search.sqlite" + file).size() > 0);

        const QStringList before = filesOf(folder);
        {
            const auto database = open(folder + "/search.sqlite");
            QVERIFY2(database, qPrintable(takeLog().join('\n')));
            if (file == "-wal") QCOMPARE(text(*database, "select name from area"), "Testland");
            readAll(*database);
            database->isIntact();
            QCOMPARE(filesOf(folder), before);
        }
        QCOMPARE(filesOf(folder), before);
    }

    void onlyReads_data() {
        QTest::addColumn<QByteArray>("sql");
        for (const char *sql :
             {"insert into meta values('a','b')",
              "update area set name='x'",
              "delete from detail",
              "insert into words(words) values('rebuild')",
              "insert into words_config values('x', 1)",
              "create table evil(x)",
              "create temp table evil(x)",
              "create temp view evil as select 1",
              "drop table meta",
              "drop table temp.vocabulary",
              "create virtual table temp.evil using fts5(x)",
              "attach ':memory:' as evil",
              "attach 'evil.sqlite' as evil",
              "vacuum",
              "vacuum into 'evil.sqlite'",
              "analyze",
              "reindex",
              "begin",
              "savepoint evil",
              "pragma journal_mode=wal",
              "pragma journal_mode",
              "pragma writable_schema=on",
              "pragma mmap_size=1000000",
              "pragma cache_size=1000000",
              "pragma user_version=1",
              "pragma main.table_info(meta)",
              "select load_extension('evil')",
              "select * from pragma_table_info('meta')",
              "select \"no such name\"",
              "select * from missing",
              "select json('{}')",
              "select count(*) from poi",
              "select COUNT(id) from poi",
              "select id from area where (select count(*) from poi) > 1",
              "no sql at all"})
            QTest::newRow(sql) << QByteArray(sql);
    }
    /** All statements are ours, but a mistake there must not have an effect */
    void onlyReads() {
        QFETCH(QByteArray, sql);
        const QStringList before = filesOf(m_folder.path());
        const auto database = open(m_path);
        QVERIFY(database);
        QCOMPARE(text(*database, sql.constData()), "nothing");
        QVERIFY(database->failed());
        /* there are no answers any more, and only one message */
        QCOMPARE(text(*database, "select name from area"), "nothing");
        const QStringList messages = takeLog();
        QCOMPARE(messages.size(), 1);
        QVERIFY2(messages[0].contains("good.sqlite"), qPrintable(messages[0]));
        QCOMPARE(filesOf(m_folder.path()), before);
        QVERIFY(!QFile::exists("evil.sqlite"));
    }

    void options() {
        for (const char *option :
             {"ENABLE_FTS5", "THREADSAFE=2", "OMIT_LOAD_EXTENSION", "OMIT_SHARED_CACHE", "OMIT_DEPRECATED", "OMIT_JSON",
              "DQS=0", "MAX_ATTACHED=0", "MAX_LENGTH=4000000", "MAX_SQL_LENGTH=100000", "MAX_MMAP_SIZE=0",
              "MAX_WORKER_THREADS=0", "TEMP_STORE=3", "DEFAULT_CACHE_SIZE=-1000", "MAX_MEMORY=67108864"})
            QVERIFY2(sqlite3_compileoption_used(option), option);
    }

    /** A statement of its own can be used for two questions at the same time, and has nothing of the last one */
    void severalQueries() {
        const auto database = open(m_path);
        QVERIFY(database);
        const char *sql = "select name from place where id = ?1 or name = ?2";
        for (int i = 0; i < 3; i++) {
            auto first = database->query(sql);
            auto second = database->query(sql);
            first.bind(1, 1);
            second.bind(2, "Altdorf");
            QVERIFY(first.next() && second.next());
            QCOMPARE(first.text(0), "Neustadt");
            QCOMPARE(second.text(0), "Altdorf");
        }
        QVERIFY(!database->query(sql).next());
    }

    void rowLimit() {
        const auto database = open(m_path);
        QVERIFY(database);
        const auto count = [&](int limit) {
            auto query = database->query("select id from poi", {}, {.rows = limit});
            int ret = 0;
            while (query.next()) ret++;
            return std::pair(ret, query.isComplete());
        };
        QCOMPARE(count(10), std::pair(10, false));
        QCOMPARE(count(1999), std::pair(1999, false));
        QCOMPARE(count(2000), std::pair(2000, true));
        QCOMPARE(count(0), std::pair(0, false));
        QVERIFY(!database->failed());
    }

    /** A name can be as long as a value may be, 100 of them would be a lot of memory */
    void textLimit() {
        const QString path = copy("long.sqlite");
        SearchFile::run(path, "update poi set name=printf('%.*c', 3000000, 'x') where id < 30");
        const auto database = open(path);
        QVERIFY(database);
        auto query = database->query("select name from poi order by id", {}, {.time = no_limit});
        int count = 0;
        while (query.next()) {
            QCOMPARE(query.text(0).size(), 3000000);
            count++;
        }
        QCOMPARE(count, 3);
        QVERIFY(!query.isComplete());
        QVERIFY(!database->failed());
    }

    void timeLimit() {
        const auto database = open(m_path);
        QVERIFY(database);
        QElapsedTimer timer;
        timer.start();
        auto query = database->query(endless);
        QVERIFY(!query.bind(1, 0).next());
        QVERIFY(!query.isComplete());
        /* the default is 200 ms, but the computer can be busy */
        QVERIFY2(timer.elapsed() >= 190 && timer.elapsed() < 5000, qPrintable(QString::number(timer.elapsed())));
        /* it was no error, so the next one works */
        QVERIFY(!database->failed());
        QCOMPARE(text(*database, "select name from area"), "Testland");
        QCOMPARE(takeLog(), QStringList());
    }

    /** The pages of a table can lead to the same ones again and again */
    void endlessTable() {
        const QString path = copy("endless.sqlite");
        SearchFile::makeEndless(path, "poi");
        const auto database = open(path);
        QVERIFY(database);
        for (const char *sql :
             {"select sum(lat) from poi", "select max(lat) from poi", "select id from poi where lat = 0"}) {
            QElapsedTimer timer;
            timer.start();
            auto query = database->query(sql);
            QVERIFY2(!query.next() && !query.isComplete(), sql);
            QVERIFY2(timer.elapsed() < 5000, sql);
        }
        QVERIFY(!database->isIntact());
    }

    void openingIsCanceled() {
        const QString path = copy("slow.sqlite");
        /* SQLite reads this table when it opens the file */
        SearchFile::makeEndless(path, "sqlite_stat1");
        QString error;
        std::atomic<bool> canceled = false;
        SearchStop::Clock::time_point start, end;
        /* On a computer that is busy the other thread can be too late, after the limit for opening. Then try again. */
        for (int i = 0; i < 10 && (i == 0 || start >= end); i++) {
            canceled = false;
            error = "from before";
            std::thread other([&] {
                std::this_thread::sleep_for(50ms);
                start = SearchStop::Clock::now();
                canceled = true;
            });
            const auto database = SafeDatabase::open(path, error, SearchStop(&canceled));
            end = SearchStop::Clock::now();
            other.join();
            QVERIFY(!database);
            if (start >= end) takeLog();
        }
        const double elapsed = std::chrono::duration<double, std::milli>(end - start).count();
        QVERIFY2(elapsed > 0 && elapsed < 1000, qPrintable(QString::number(elapsed)));
        /* nothing is wrong with the file, as far as anybody knows */
        QCOMPARE(error, "");
        QVERIFY(!SafeDatabase::open(path, error, SearchStop().within(20ms)));
        QCOMPARE(error, "");
        QCOMPARE(takeLog(), QStringList());

        QElapsedTimer timer;
        timer.start();
        QVERIFY(!SafeDatabase::open(path, error));
        QVERIFY2(timer.elapsed() >= 1900 && timer.elapsed() < 10000, qPrintable(QString::number(timer.elapsed())));
        /* the next try could be fast enough, so the caller has to decide how often there is one */
        QCOMPARE(error, "");
        const QStringList messages = takeLog();
        QCOMPARE(messages.size(), 1);
        QVERIFY2(messages[0].contains("too long"), qPrintable(messages[0]));

        const auto good = open(m_path);
        QVERIFY(good);
        QVERIFY(!good->reopen(error, SearchStop(&canceled)));
        QCOMPARE(error, "");
        QVERIFY(good->reopen(error));
        QVERIFY(!good->failed());
    }

    void canceled() {
        const auto database = open(m_path);
        QVERIFY(database);
        std::atomic<bool> canceled = false;
        SearchStop::Clock::time_point start;
        std::thread other([&] {
            std::this_thread::sleep_for(50ms);
            start = SearchStop::Clock::now();
            canceled = true;
        });
        auto query = database->query(endless, SearchStop(&canceled), {.time = no_limit});
        QVERIFY(!query.bind(1, 0).next());
        const SearchStop::Clock::time_point end = SearchStop::Clock::now();
        other.join();
        QVERIFY(!query.isComplete());
        /* not before, that would be another reason */
        const double elapsed = std::chrono::duration<double, std::milli>(end - start).count();
        QVERIFY2(elapsed >= 0 && elapsed < 1000, qPrintable(QString::number(elapsed)));
        qInfo("stopped after %.3f ms", elapsed);
        /* nothing is asked if it was canceled before */
        QVERIFY(!database->query("select 1", SearchStop(&canceled)).next());
        QVERIFY(!database->isIntact(SearchStop(&canceled)));
        QVERIFY(!database->failed());
        QCOMPARE(text(*database, "select name from area"), "Testland");
    }

    /** What the user has typed is never in the log */
    void wrongQueryForWords() {
        const auto database = open(m_path);
        QVERIFY(database);
        const char *sql = "select rowid from words where words match ?1";
        for (const char *words : {"\"secret", "secret:", "secret AND", "NEAR(secret", "\"a\" secret*^"}) {
            auto query = database->query(sql);
            QVERIFY(!query.bind(1, words).next());
            QVERIFY(!query.isComplete());
            const QStringList messages = takeLog();
            QCOMPARE(messages.size(), 1);
            QVERIFY2(!messages[0].contains("secret"), qPrintable(messages[0]));
        }
        QVERIFY(!database->failed());
        QVERIFY(database->query(sql).bind(1, "\"altdorf\"").next());
    }

    /** A page that is damaged is noticed when it is read, and then all connections to the file stop */
    void damagedPage() {
        const QString path = copy("page.sqlite");
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadWrite));
        const QByteArray data = file.readAll();
        /* the shops, but not the other tables */
        const qsizetype place = data.indexOf("Shop 1000");
        QVERIFY(place > 0);
        QVERIFY(file.seek(place / 4096 * 4096));
        file.write(QByteArray(4096, '\xff'));
        file.close();
        const auto first = open(path);
        QVERIFY(first);
        QString error;
        const auto second = first->reopen(error);
        QVERIFY(second);
        QCOMPARE(text(*second, "select name from area"), "Testland");
        auto query = first->query("select name from poi");
        while (query.next()) {
        }
        QVERIFY(!query.isComplete());
        QVERIFY(first->failed() && second->failed());
        QCOMPARE(text(*second, "select name from area"), "nothing");
        QVERIFY(!second->query("select name from poi").next());
        const QStringList messages = takeLog();
        QCOMPARE(messages.size(), 1);
        QVERIFY2(messages[0].contains("page.sqlite") && messages[0].contains("malformed"), qPrintable(messages[0]));
        QVERIFY(!open(path)->isIntact());
    }

    void threads() {
        const QString other = copy("other.sqlite");
        SearchFile::run(other, "update area set name='Otherland'");
        const auto first = open(m_path);
        QVERIFY(first);
        std::atomic<int> right = 0;
        const auto read = [&right](SafeDatabase *database, const char *name) {
            for (int i = 0; database && i < 20; i++) {
                const Contents contents = readAll(*database, {.time = no_limit});
                right += contents.complete && contents.houses == 3 && text(*database, "select name from area") == name;
            }
        };
        /* On a busy computer, and with ThreadSanitizer, the time to open it isn't always enough */
        const auto patiently = [](const auto &open_it) {
            std::unique_ptr<SafeDatabase> ret;
            for (int i = 0; !ret && i < 20; i++) ret = open_it();
            return ret;
        };
        std::vector<std::thread> threads;
        threads.emplace_back([&] { read(first.get(), "Testland"); });
        threads.emplace_back([&] { read(patiently([&] { return open(other); }).get(), "Otherland"); });
        threads.emplace_back([&] {
            QString error;
            read(patiently([&] { return first->reopen(error); }).get(), "Testland");
        });
        for (std::thread &thread : threads) thread.join();
        QCOMPARE(right, 60);
        QStringList messages = takeLog();
        messages.removeIf([](const QString &message) { return message.contains("it takes too long to open it"); });
        QCOMPARE(messages, QStringList());
    }

    /** Also if the file asks for a larger cache: an old feature of SQLite, it has a place for that */
    void memory() {
        const QString path = copy("large.sqlite");
        SearchFile::run(
            path,
            "with recursive n(i) as (select 1 union all select i+1 from n where i<200000) insert into detail "
            "select i,2,printf('%.*c', 60, 'x') from n;");
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadWrite) && file.size() > 10'000'000 && file.seek(48));
        QCOMPARE(file.write(QByteArray::fromHex("00100000")), 4);
        file.close();
        const auto database = open(path);
        QVERIFY(database);
        const sqlite3_int64 before = sqlite3_memory_used();
        sqlite3_memory_highwater(1);
        const Contents contents = readAll(*database, {.rows = 1'000'000, .time = no_limit});
        QVERIFY(contents.complete && contents.rows > 200'000);
        const sqlite3_int64 highest = sqlite3_memory_highwater(0) - before;
        qInfo(
            "%lld KB when it was opened, at most %lld KB more to read all of %lld KB", before / 1024, highest / 1024,
            QFileInfo(path).size() / 1024);
        QVERIFY(highest < 2'000'000);
    }

    /** SQLite never needs more than a limit for all files together. Only the query that wants more ends. */
    void memoryLimit() {
        const auto database = open(m_path);
        QVERIFY(database);
        /* sorts everything in the memory */
        const char *sql =
            "with recursive n(i) as (select 1 union all select i + 1 from n where i < 10000000) "
            "select i, printf('%.*c', 1000, 'x') as t from n order by t || i desc limit 100000";
        for (int i = 0; i < 2; i++) {
            {
                auto query = database->query(sql, {}, {.time = no_limit});
                QVERIFY(!query.next());
                QVERIFY(!query.isComplete());
            }
            QVERIFY(!database->failed());
            const Contents contents = readAll(*database, {.time = no_limit});
            QVERIFY(contents.complete);
            QCOMPARE(contents.houses, 3);
        }
        const QStringList messages = takeLog();
        QCOMPARE(messages.size(), 1);
        QVERIFY2(
            messages[0].contains("Not enough memory") && messages[0].contains("good.sqlite"), qPrintable(messages[0]));
    }

    /** The memory can be used up by other files at any moment. That is no reason to call this one damaged. */
    void othersUseTheMemory() {
        const QString path = copy("bystander.sqlite");
        const auto database = open(path);
        QVERIFY(database);
        const Contents all = readAll(*database, {.time = no_limit});
        QVERIFY(all.complete);
        const sqlite3_int64 limit = sqlite3_hard_heap_limit64(-1);
        QCOMPARE(limit, 67108864);
        struct Reset {
            sqlite3_int64 limit;
            ~Reset() { sqlite3_hard_heap_limit64(limit); }
        } reset{limit};

        int refused = 0, incomplete = 0, complete = 0;
        for (int more = 0; more < 1'500'000; more += more < 200'000 ? 1'500 : 50'000) {
            sqlite3_hard_heap_limit64(std::max<sqlite3_int64>(1, sqlite3_memory_used() + more));
            QString error;
            const auto other = SafeDatabase::open(path, error);
            QCOMPARE(error, "");
            refused += !other;
            for (SafeDatabase *one : {database.get(), other.get()}) {
                if (!one) continue;
                const Contents contents = readAll(*one, {.time = no_limit});
                QVERIFY(!one->failed());
                /* what is missing must not be missing in silence */
                if (contents.complete) QCOMPARE(contents.rows, all.rows);
                (contents.complete ? complete : incomplete)++;
            }
            sqlite3_hard_heap_limit64(limit);
        }
        qInfo("%d times not opened, %d times incomplete, %d times complete", refused, incomplete, complete);
        QVERIFY(refused && incomplete && complete);
        QCOMPARE(readAll(*database, {.time = no_limit}).rows, all.rows);
        for (const QString &message : takeLog()) QVERIFY2(message.contains("Not enough memory"), qPrintable(message));
    }

    void randomDamage() {
        QFile file(m_path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray good = file.readAll();
        QRandomGenerator random(static_cast<quint32>(qEnvironmentVariableIntValue("NAVIT_TEST_FUZZ_SEED") + 1));
        const int seconds = qEnvironmentVariableIntValue("NAVIT_TEST_FUZZ_SECONDS");
        const QString path = m_folder.filePath("damaged.sqlite");
        QElapsedTimer timer;
        timer.start();
        int count = 0, refused = 0, failed = 0, noticed = 0, readable = 0;
        qint64 longest = 0;
        while (count < 400 || timer.elapsed() < 1000 * seconds) {
            QByteArray data = good;
            /* most of the pages have only names, so half of the bytes are at the beginning of a page */
            for (int i = count % 3 ? random.bounded(1, 200) : 1; i > 0; i--) {
                qsizetype place = random.bounded(data.size());
                if (i % 2) place = place / 4096 * 4096 + random.bounded(count % 2 ? 100 : 12);
                data[place] = static_cast<char>(random.bounded(256));
            }
            /* most files would be refused because of a few bytes */
            if (count % 4) data.replace(0, 100, good.first(100));
            QFile damaged(path);
            QVERIFY(damaged.open(QIODevice::WriteOnly));
            QCOMPARE(damaged.write(data), data.size());
            damaged.close();

            count++;
            QElapsedTimer one;
            one.start();
            QString error;
            const auto database = SafeDatabase::open(path, error);
            if (!database) {
                refused++;
                QVERIFY(!error.isEmpty());
                continue;
            }
            readAll(*database);
            const bool was_read = !database->failed();
            readable += was_read;
            failed += !was_read;
            if (was_read) noticed += !database->isIntact();
            longest = std::max(longest, one.elapsed());
        }
        QVERIFY(refused && failed && noticed);
        /* each of the 20 questions has 200 ms, but the computer can be busy */
        QVERIFY2(longest < 10000, qPrintable(QString::number(longest)));
        qInfo(
            "%d files: %d refused, %d failed later, %d could be read (damage found in %d of them), at most %lld ms",
            count, refused, failed, readable, noticed, longest);
    }

    /** Another library or Qt can bring its own SQLite, none of them must call the functions of the other one */
    void sqliteIsHidden() {
#ifdef NAVIT_TEST_SEARCH_MODULE
        QLibrary module(NAVIT_TEST_SEARCH_MODULE);
        QVERIFY2(module.load(), qPrintable(module.errorString()));
        const auto can_open = reinterpret_cast<bool (*)(const char *)>(module.resolve("can_open_search_index"));
        QVERIFY(can_open);
        QVERIFY(can_open(m_path.toUtf8().constData()));
        for (const char *name :
             {"sqlite3_open", "sqlite3_open_v2", "sqlite3_initialize", "sqlite3_step", "sqlite3_version"})
            QVERIFY2(!module.resolve(name), name);
#else
        QSKIP("The plugins are a part of the program");
#endif
    }

    void realIndex() {
        const QString path = qEnvironmentVariable("NAVIT_TEST_SEARCH_INDEX");
        if (path.isEmpty()) QSKIP("Set NAVIT_TEST_SEARCH_INDEX to the search.sqlite of a package");
        QElapsedTimer timer;
        timer.start();
        const auto database = open(path);
        QVERIFY2(database, qPrintable(takeLog().join('\n')));
        qInfo("opened in %.2f ms", double(timer.nsecsElapsed()) / 1e6);
        timer.restart();
        QVERIFY(database->isIntact());
        qInfo("checked in %lld ms", timer.restart());
        const Contents contents = readAll(*database, {.rows = 100'000'000, .time = no_limit});
        QVERIFY(contents.complete && contents.rows > 0 && contents.houses > 0);
        QCOMPARE(contents.bad_lists, 0);
        qInfo("%d rows and %d houses in %lld ms", contents.rows, contents.houses, timer.elapsed());
        QVERIFY(!database->failed());
    }
};

QTEST_GUILESS_MAIN(TestSafeDatabase)
#include "testSafeDatabase.moc"
