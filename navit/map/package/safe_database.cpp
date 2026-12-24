#include "safe_database.h"

#include <algorithm>
#include <atomic>
#include <bitset>
#include <cstring>
#include <iterator>
#include <optional>
#include <string_view>
#include <utility>

#include <sqlite3.h>

#include <QByteArray>
#include <QFileInfo>
#include <QUrl>

#include "core/logging.h"
#include "core/translations.h"
#include "search_schema.h"

using Translations::translate;

namespace {

/** How many steps SQLite does until it asks whether to go on. The full-text search needs milliseconds for some of its
 * steps, so there are few. With fewer ones nothing got faster or slower. */
constexpr int steps_between_checks = 20;
/** To open a file. It takes some milliseconds, but the disk can be slow. */
constexpr std::chrono::seconds max_time_to_open(2);
/** The full-text index can have several parts, and each word is looked up in all of them. A finished one has a single
 * part, but it is also right with a few. SQLite would accept 2000, and can't be stopped while it begins with them. */
constexpr int max_word_segments = 16;
/** All texts of a query together, in the file. The largest one that is needed is the list of all words. */
constexpr std::size_t max_text_size = 8'000'000;
/** If there are more, some of them weren't meant to be kept */
constexpr std::size_t max_idle_statements = 64;

bool isWordCharacter(char c) {
    const auto byte = static_cast<unsigned char>(c);
    return byte >= 0x80 || (byte >= '0' && byte <= '9') || (byte >= 'A' && byte <= 'Z') ||
           (byte >= 'a' && byte <= 'z') || byte == '_' || byte == '$';
}

/** @return A statement without comments, and only with the spaces that it needs */
std::string withoutComments(std::string_view sql) {
    std::string ret;
    bool space = false;
    const auto append = [&](std::string_view part) {
        if (space && !ret.empty() && isWordCharacter(ret.back()) && isWordCharacter(part.front())) ret += ' ';
        space = false;
        ret += part;
    };
    /* the end of a part, which has everything up to and including a text */
    const auto after = [&](std::size_t from, std::string_view text) {
        const std::size_t end = sql.find(text, from);
        return end == std::string_view::npos ? sql.size() : end + text.size();
    };
    for (std::size_t i = 0; i < sql.size();) {
        const std::string_view rest = sql.substr(i);
        std::size_t end = i + 1;
        if (rest.starts_with("--") || rest.starts_with("/*")) {
            end = rest[0] == '-' ? after(i, "\n") : after(i + 2, "*/");
            space = true;
        }
        else if (std::strchr(" \t\r\n\f", rest[0]) && rest[0]) {
            space = true;
        }
        else {
            /* what looks like a comment in quotes is none */
            if (std::strchr("'\"`[", rest[0]) && rest[0]) end = after(i + 1, rest[0] == '[' ? "]" : rest.substr(0, 1));
            append(sql.substr(i, end - i));
        }
        i = end;
    }
    return ret;
}

std::string_view text_of(sqlite3_stmt *statement, int column) {
    const unsigned char *text = sqlite3_column_text(statement, column);
    if (!text) return {};
    return {reinterpret_cast<const char *>(text), static_cast<std::size_t>(sqlite3_column_bytes(statement, column))};
}

std::span<const unsigned char> blob_of(sqlite3_stmt *statement, int column) {
    const void *data = sqlite3_column_blob(statement, column);
    if (!data) return {};
    return {
        static_cast<const unsigned char *>(data), static_cast<std::size_t>(sqlite3_column_bytes(statement, column))};
}

/** The file belongs to somebody else, and its names could have line breaks */
QString shown(std::string_view name) { return QString::fromUtf8(name.substr(0, 60)).simplified(); }

/**
 * @brief Whether a table or an index can be from a later version of the format
 *
 * Nothing reads it, so it doesn't matter what is in it. But it must not be something else: SQLite only looks at the
 * statement, whatever the other columns say.
 */
bool isLaterObject(std::string_view type, std::string_view name, std::string_view table, std::string_view sql) {
    const auto isName = [](std::string_view text) {
        return !text.empty() && std::ranges::all_of(text, isWordCharacter);
    };
    const auto is = [](std::string_view a, std::string_view b) {
        return a.size() == b.size() && sqlite3_strnicmp(a.data(), b.data(), static_cast<int>(a.size())) == 0;
    };
    const auto startsWith = [&](std::string_view text, const std::string &start) {
        return is(text.substr(0, start.size()), start);
    };
    const auto isKnown = [&](const SearchSchema::Object &object) { return is(object.table, table); };
    if (!isName(name) || !isName(table) || std::ranges::any_of(SearchSchema::objects, isKnown)) return false;
    if (startsWith(table, "sqlite_")) return false;
    if (type == "table") return name == table && startsWith(sql, "CREATE TABLE " + std::string(name) + '(');
    if (type != "index") return false;
    if (sql.empty()) return name.starts_with("sqlite_autoindex_" + std::string(table) + '_');
    const std::string index = "INDEX " + std::string(name) + " ON " + std::string(table) + '(';
    return startsWith(sql, "CREATE " + index) || startsWith(sql, "CREATE UNIQUE " + index);
}

/** Called for everything that a statement does, when it is prepared */
int authorize(void *, int action, const char *name, const char *function, const char *, const char *) {
    switch (action) {
        case SQLITE_SELECT:
        case SQLITE_READ:
        case SQLITE_RECURSIVE:
            return SQLITE_OK;
        case SQLITE_FUNCTION:
            /* Counts a whole table in one step, without asking whether to go on. In a damaged file the pages of a table
             * can lead to the same ones again and again, so that this would never end. */
            return function && sqlite3_stricmp(function, "count") == 0 ? SQLITE_DENY : SQLITE_OK;
        case SQLITE_PRAGMA: {
            /* FTS5 needs the first one */
            const std::string_view pragma(name ? name : "");
            return pragma == "data_version" || pragma == "quick_check" ? SQLITE_OK : SQLITE_DENY;
        }
        default:
            return SQLITE_DENY;
    }
}

/** @return How many parts the full-text index has, from its list of them. Nothing if there is no list. */
std::optional<int> wordSegments(std::span<const unsigned char> list) {
    std::size_t place = 4;
    constexpr unsigned char later_version[] = {0xff, 0, 0, 1};
    if (list.size() >= 8 && std::ranges::equal(list.subspan(4, 4), later_version)) place = 8;
    /* The number of levels, and then the one of the parts. FTS5 checks that the list has as many as it says. */
    int number = 0;
    for (int i = 0; i < 2; i++) {
        number = 0;
        unsigned char byte = 0x80;
        for (int length = 0; byte & 0x80; length++) {
            /* two bytes are enough for the 2000 of SQLite */
            if (place >= list.size() || length == 2) return std::nullopt;
            byte = list[place++];
            number = number * 128 + (byte & 0x7f);
        }
    }
    return number;
}

}  // namespace

/** What the connections to a file have in common */
struct SafeDatabase::File {
    QString path;
    std::atomic<bool> failed = false;
    std::atomic<bool> needed_memory = false; /**< Too much of it, this is only logged once */
};

void SafeDatabase::Close::operator()(sqlite3 *handle) const { sqlite3_close(handle); }

SafeDatabase::SafeDatabase(std::shared_ptr<File> file) : m_file(std::move(file)) {}

SafeDatabase::~SafeDatabase() {
    for (const auto &[sql, statement] : m_idle) sqlite3_finalize(statement);
}

std::unique_ptr<SafeDatabase> SafeDatabase::open(const QString &path, QString &error, const SearchStop &stop) {
    auto file = std::make_shared<File>();
    file->path = QFileInfo(path).absoluteFilePath();
    return connect(std::move(file), error, stop);
}

std::unique_ptr<SafeDatabase> SafeDatabase::reopen(QString &error, const SearchStop &stop) const {
    return connect(m_file, error, stop);
}

std::unique_ptr<SafeDatabase> SafeDatabase::connect(
    std::shared_ptr<File> file, QString &error, const SearchStop &stop) {
    error.clear();
    if (stop.isDue()) return nullptr;
    std::unique_ptr<SafeDatabase> ret(new SafeDatabase(std::move(file)));
    if (ret->prepare(error, stop)) return ret;
    return nullptr;
}

bool SafeDatabase::prepare(QString &error, const SearchStop &caller) {
    const SearchStop stop = caller.within(max_time_to_open);
    const QString &path = m_file->path;
    const auto refuse = [&error](const QString &reason) {
        error = reason;
        return false;
    };
    /* a folder or a device would be opened, too */
    if (!QFileInfo(path).isFile()) return refuse(translate("the file is missing"));

    const auto tooSlow = [&] {
        if (caller.isDue()) return false;
        qCInfo(lcMap).noquote() << "Can't use" << path + ": it takes too long to open it";
        return refuse(translate("the file can't be read"));
    };
    const auto damaged = [&](const QString &detail) {
        /* whatever is wrong may only be a result of these two */
        if (stop.isDue()) return tooSlow();
        if ((sqlite3_errcode(m_handle.get()) & 0xff) == SQLITE_NOMEM) {
            stopped(SQLITE_NOMEM);
            return false;
        }
        qCInfo(lcMap).noquote() << "Can't use" << path + ":" << detail;
        return refuse(translate("the file is damaged"));
    };
    const auto unreadable = [&](int code) { return damaged(QString::fromUtf8(sqlite3_errstr(code))); };
    /* `immutable` is only possible with a URL: no locks, and it doesn't look for the files of an unfinished change */
    const QByteArray url = "file://" + QByteArray(path.startsWith(u'/') ? "" : "/") +
                           QUrl::toPercentEncoding(path, "/:") + "?mode=ro&immutable=1";
    sqlite3 *handle = nullptr;
    const int flags = SQLITE_OPEN_READONLY | SQLITE_OPEN_URI | SQLITE_OPEN_EXRESCODE;
    int result = sqlite3_open_v2(url.constData(), &handle, flags, nullptr);
    m_handle.reset(handle);
    if (result != SQLITE_OK) return unreadable(result);

    /* Before anything is read. DEFENSIVE is against changes of the internal tables, there is no way to change anything
     * anyway. A trigger or a view would do something that isn't in our statements. */
    for (const auto &[setting, value] :
         {std::pair(SQLITE_DBCONFIG_DEFENSIVE, 1), std::pair(SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0),
          std::pair(SQLITE_DBCONFIG_ENABLE_TRIGGER, 0), std::pair(SQLITE_DBCONFIG_ENABLE_VIEW, 0),
          std::pair(SQLITE_DBCONFIG_ENABLE_LOAD_EXTENSION, 0), std::pair(SQLITE_DBCONFIG_WRITABLE_SCHEMA, 0)}) {
        int now = -1;
        result = sqlite3_db_config(handle, setting, value, &now);
        if (result != SQLITE_OK || now != value) return damaged(QStringLiteral("no safe settings"));
    }
    sqlite3_progress_handler(
        handle, steps_between_checks,
        [](void *database) {
            const SearchStop *stop = static_cast<const SafeDatabase *>(database)->m_stop;
            return stop && stop->isDue() ? 1 : 0;
        },
        this);
    m_stop = &stop;
    struct Reset {
        SafeDatabase &database;
        ~Reset() { database.m_stop = nullptr; }
    } reset{*this};

    /* Look for cells that are larger than their page. The next ones don't need the tables, which SQLite only reads
     * after them. */
    result = sqlite3_exec(handle, "PRAGMA cell_size_check=ON", nullptr, nullptr, nullptr);
    if (result != SQLITE_OK) return unreadable(result);
    const auto number = [&](const char *sql) -> std::optional<int> {
        sqlite3_stmt *statement = nullptr;
        result = sqlite3_prepare_v2(handle, sql, -1, &statement, nullptr);
        if (result == SQLITE_OK) result = sqlite3_step(statement);
        const auto ret = result == SQLITE_ROW ? std::optional(sqlite3_column_int(statement, 0)) : std::nullopt;
        sqlite3_finalize(statement);
        return ret;
    };
    const std::optional<int> id = number("PRAGMA application_id");
    const std::optional<int> version = id ? number("PRAGMA user_version") : std::nullopt;
    if (!version) return unreadable(result);
    if (*id != SearchSchema::application_id) return damaged(QStringLiteral("it isn't an index for the search"));
    if (*version >= 1000 * (SearchSchema::major_version + 1))
        return refuse(translate("this version of Navit is too old"));
    if (*version < 1000 * SearchSchema::major_version) return refuse(translate("the data is too old for this Navit"));

    if (const QString problem = checkSchema(*version % 1000, result); !problem.isEmpty()) return damaged(problem);
    if (result != SQLITE_OK) return unreadable(result);
    /* SQLite would read zeros if only a part of the last page is missing */
    const std::optional<qint64> pages = number("PRAGMA page_count");
    const std::optional<qint64> page_size = pages ? number("PRAGMA page_size") : std::nullopt;
    if (!page_size) return unreadable(result);
    if (*pages * *page_size != QFileInfo(path).size()) return damaged(QStringLiteral("it has the wrong size"));

    /* This also shows whether the words have a format that FTS5 can read */
    for (const char *sql : {SearchSchema::vocabulary, "SELECT rowid FROM words LIMIT 0"}) {
        result = sqlite3_exec(handle, sql, nullptr, nullptr, nullptr);
        if (result != SQLITE_OK) return unreadable(result);
    }
    sqlite3_stmt *statement = nullptr;
    result = sqlite3_prepare_v2(handle, SearchSchema::word_segments, -1, &statement, nullptr);
    if (result == SQLITE_OK) result = sqlite3_step(statement);
    const std::optional<int> segments = result == SQLITE_ROW ? wordSegments(blob_of(statement, 0)) : std::nullopt;
    sqlite3_finalize(statement);
    if (result != SQLITE_ROW && result != SQLITE_DONE) return unreadable(result);
    if (!segments) return damaged(QStringLiteral("the list of words has no beginning"));
    if (*segments > max_word_segments) return damaged(QStringLiteral("the list of words has too many parts"));

    /* SQLite goes on without the statistics if it was stopped while it read them */
    if (stop.isDue()) return tooSlow();
    sqlite3_set_authorizer(handle, authorize, nullptr);
    return true;
}

QString SafeDatabase::checkSchema(int minor_version, int &result) {
    sqlite3_stmt *statement = nullptr;
    /* SQLite reads all of them before it answers. The number is limited by SQLITE_MAX_SCHEMA. */
    result = sqlite3_prepare_v2(
        m_handle.get(), "SELECT type, name, tbl_name, sql FROM sqlite_schema", -1, &statement, nullptr);
    std::bitset<std::size(SearchSchema::objects)> found;
    QString ret;
    while (result == SQLITE_OK || result == SQLITE_ROW) {
        result = sqlite3_step(statement);
        if (result != SQLITE_ROW) break;
        const std::string_view type = text_of(statement, 0), name = text_of(statement, 1),
                               table = text_of(statement, 2);
        const std::string sql = withoutComments(text_of(statement, 3));
        const auto isSame = [&](const SearchSchema::Object &object) {
            return type == object.type && name == object.name && table == object.table &&
                   sql == withoutComments(object.sql ? object.sql : "");
        };
        const auto known = std::ranges::find_if(SearchSchema::objects, isSame);
        bool expected = false;
        if (known != std::end(SearchSchema::objects)) {
            /* SQLite doesn't refuse a second row for the index of a UNIQUE */
            const auto index = static_cast<std::size_t>(known - std::begin(SearchSchema::objects));
            expected = !found[index];
            found.set(index);
        }
        else {
            expected = isSame(SearchSchema::statistics) ||
                       (minor_version > SearchSchema::minor_version && isLaterObject(type, name, table, sql));
        }
        if (!expected) {
            ret = QStringLiteral("unexpected %1 %2").arg(shown(type), shown(name));
            break;
        }
    }
    if (result == SQLITE_DONE) {
        result = SQLITE_OK;
        if (!found.all()) ret = QStringLiteral("a table is missing");
    }
    sqlite3_finalize(statement);
    return ret;
}

bool SafeDatabase::failed() const { return m_file->failed; }

void SafeDatabase::fail(const char *reason) {
    if (!m_file->failed.exchange(true))
        qCCritical(lcMap).noquote() << "Can't search in" << m_file->path + ":" << reason;
}

void SafeDatabase::stopped(int result) {
    switch (result & 0xff) {
        case SQLITE_INTERRUPT:
            return;
        case SQLITE_NOMEM:
            /* All files share the memory, so another one may have used it */
            if (!m_file->needed_memory.exchange(true))
                qCWarning(lcMap).noquote()
                    << "Not enough memory to search in" << m_file->path + ", some results are missing";
            return;
        default:
            fail(sqlite3_errstr(result));
    }
}

bool SafeDatabase::isIntact(const SearchStop &stop) {
    Query check = query("PRAGMA quick_check(1)", stop, {.time = std::chrono::hours(1)});
    return check.next() && check.text(0) == QLatin1String("ok");
}

SafeDatabase::Query::Query(SafeDatabase &database, const char *sql, const SearchStop &stop, const Limits &limits)
    : m_database(database), m_statement(nullptr), m_stop(stop.within(limits.time)), m_rows_left(limits.rows) {
    if (database.failed()) return;
    if (const auto idle = database.m_idle.find(sql); idle != database.m_idle.end()) {
        m_statement = idle->second;
        database.m_idle.erase(idle);
        return;
    }
    sqlite3 *handle = database.m_handle.get();
    /* SQLite reads the tables again if there wasn't enough memory for something before */
    database.m_stop = &m_stop;
    const int result = sqlite3_prepare_v3(handle, sql, -1, SQLITE_PREPARE_PERSISTENT, &m_statement, nullptr);
    database.m_stop = nullptr;
    /* the message has the name of what is wrong in the statement */
    if ((result & 0xff) == SQLITE_ERROR || (result & 0xff) == SQLITE_AUTH)
        database.fail(sqlite3_errmsg(handle));
    else if (result != SQLITE_OK)
        database.stopped(result);
}

SafeDatabase::Query::~Query() {
    if (!m_statement) return;
    sqlite3_reset(m_statement);
    sqlite3_clear_bindings(m_statement);
    if (m_database.m_idle.size() < max_idle_statements)
        m_database.m_idle.emplace(sqlite3_sql(m_statement), m_statement);
    else
        sqlite3_finalize(m_statement);
}

SafeDatabase::Query &SafeDatabase::Query::bind(int parameter, qint64 value) {
    return m_statement ? bound(sqlite3_bind_int64(m_statement, parameter, value)) : *this;
}

SafeDatabase::Query &SafeDatabase::Query::bind(int parameter, const QString &value) {
    if (!m_statement) return *this;
    const QByteArray text = value.toUtf8();
    return bound(
        sqlite3_bind_text(m_statement, parameter, text.constData(), static_cast<int>(text.size()), SQLITE_TRANSIENT));
}

SafeDatabase::Query &SafeDatabase::Query::bound(int result) {
    if (result == SQLITE_OK) return *this;
    m_rows_left = -1;
    if (result == SQLITE_NOMEM)
        m_database.stopped(result);
    else
        qCWarning(lcMap).noquote() << "Wrong parameter for" << m_database.m_file->path + ":"
                                   << sqlite3_sql(m_statement);
    return *this;
}

bool SafeDatabase::Query::next() {
    if (!m_statement || m_rows_left < 0 || m_complete) return false;
    if (m_stop.isDue() || m_text_size > max_text_size) {
        m_rows_left = -1;
        return false;
    }
    m_database.m_stop = &m_stop;
    const int result = sqlite3_step(m_statement);
    m_database.m_stop = nullptr;
    /* the one after the last row only shows that there are more */
    if (result == SQLITE_ROW) return m_rows_left-- > 0;
    m_rows_left = -1;
    m_complete = result == SQLITE_DONE;
    /* The message of SQLite could have what the user has typed. For example if a query for FTS5 has a wrong syntax:
     * that is a mistake of Navit and not of the file, the next one may be all right. */
    if ((result & 0xff) == SQLITE_ERROR)
        qCWarning(lcMap).noquote() << "Can't ask" << m_database.m_file->path + ":" << sqlite3_sql(m_statement);
    else if (!m_complete)
        m_database.stopped(result);
    return false;
}

bool SafeDatabase::Query::isNull(int column) const { return sqlite3_column_type(m_statement, column) == SQLITE_NULL; }

qint64 SafeDatabase::Query::integer(int column) const { return sqlite3_column_int64(m_statement, column); }

QString SafeDatabase::Query::text(int column) const {
    const std::string_view text = text_of(m_statement, column);
    m_text_size += text.size();
    return QString::fromUtf8(text);
}

std::span<const unsigned char> SafeDatabase::Query::blob(int column) const { return blob_of(m_statement, column); }
