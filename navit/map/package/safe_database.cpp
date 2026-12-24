#include "safe_database.h"

#include <algorithm>
#include <atomic>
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
 * steps, so there are few. Asking takes much less time than the steps. */
constexpr int steps_between_checks = 100;
/** To open a file. It takes about a millisecond, but the disk can be slow. */
constexpr std::chrono::seconds max_time_to_open(10);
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
int authorize(void *, int action, const char *name, const char *, const char *, const char *) {
    switch (action) {
        case SQLITE_SELECT:
        case SQLITE_READ:
        case SQLITE_FUNCTION:
        case SQLITE_RECURSIVE:
            return SQLITE_OK;
        case SQLITE_PRAGMA: {
            /* FTS5 needs the first one */
            const std::string_view pragma(name ? name : "");
            return pragma == "data_version" || pragma == "quick_check" ? SQLITE_OK : SQLITE_DENY;
        }
        default:
            return SQLITE_DENY;
    }
}

}  // namespace

/** What the connections to a file have in common */
struct SafeDatabase::File {
    QString path;
    std::atomic<bool> failed = false;
};

void SafeDatabase::Close::operator()(sqlite3 *handle) const { sqlite3_close(handle); }

SafeDatabase::SafeDatabase(std::shared_ptr<File> file) : m_file(std::move(file)) {}

SafeDatabase::~SafeDatabase() {
    for (const auto &[sql, statement] : m_idle) sqlite3_finalize(statement);
}

std::unique_ptr<SafeDatabase> SafeDatabase::open(const QString &path, QString &error) {
    auto file = std::make_shared<File>();
    file->path = QFileInfo(path).absoluteFilePath();
    return connect(std::move(file), error);
}

std::unique_ptr<SafeDatabase> SafeDatabase::reopen(QString &error) const { return connect(m_file, error); }

std::unique_ptr<SafeDatabase> SafeDatabase::connect(std::shared_ptr<File> file, QString &error) {
    std::unique_ptr<SafeDatabase> ret(new SafeDatabase(std::move(file)));
    error = ret->prepare();
    if (error.isEmpty()) return ret;
    return nullptr;
}

QString SafeDatabase::prepare() {
    const QString &path = m_file->path;
    /* a folder or a device would be opened, too */
    if (!QFileInfo(path).isFile()) return translate("the file is missing");

    const auto damaged = [&path](const QString &detail) {
        qCInfo(lcMap).noquote() << "Can't use" << path + ":" << detail;
        return translate("the file is damaged");
    };
    /* `immutable` is only possible with a URL: no locks, and it doesn't look for the files of an unfinished change */
    const QByteArray url = "file://" + QByteArray(path.startsWith(u'/') ? "" : "/") +
                           QUrl::toPercentEncoding(path, "/:") + "?mode=ro&immutable=1";
    sqlite3 *handle = nullptr;
    const int flags = SQLITE_OPEN_READONLY | SQLITE_OPEN_URI | SQLITE_OPEN_EXRESCODE;
    int result = sqlite3_open_v2(url.constData(), &handle, flags, nullptr);
    m_handle.reset(handle);
    if (result != SQLITE_OK) return damaged(QString::fromUtf8(sqlite3_errstr(result)));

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
    const SearchStop stop = SearchStop().within(max_time_to_open);
    m_stop = &stop;
    struct Reset {
        SafeDatabase &database;
        ~Reset() { database.m_stop = nullptr; }
    } reset{*this};

    /* Look for cells that are larger than their page. The next ones don't need the tables, which SQLite only reads
     * after them. */
    result = sqlite3_exec(handle, "PRAGMA cell_size_check=ON", nullptr, nullptr, nullptr);
    if (result != SQLITE_OK) return damaged(QString::fromUtf8(sqlite3_errstr(result)));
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
    if (!version) return damaged(QString::fromUtf8(sqlite3_errstr(result)));
    if (*id != SearchSchema::application_id) return damaged(QStringLiteral("it isn't an index for the search"));
    if (*version >= 1000 * (SearchSchema::major_version + 1)) return translate("this version of Navit is too old");
    if (*version < 1000 * SearchSchema::major_version) return translate("the data is too old for this Navit");

    if (const QString problem = checkSchema(*version % 1000); !problem.isEmpty()) return damaged(problem);
    /* SQLite would read zeros if only a part of the last page is missing */
    const qint64 pages = number("PRAGMA page_count").value_or(0), page_size = number("PRAGMA page_size").value_or(0);
    if (pages * page_size != QFileInfo(path).size()) return damaged(QStringLiteral("it has the wrong size"));

    /* This also shows whether the words have a format that FTS5 can read */
    for (const char *sql : {SearchSchema::vocabulary, "SELECT rowid FROM words LIMIT 0"}) {
        result = sqlite3_exec(handle, sql, nullptr, nullptr, nullptr);
        if (result != SQLITE_OK) return damaged(QString::fromUtf8(sqlite3_errstr(result)));
    }
    sqlite3_set_authorizer(handle, authorize, nullptr);
    return {};
}

QString SafeDatabase::checkSchema(int minor_version) {
    sqlite3_stmt *statement = nullptr;
    /* SQLite reads all of them before it answers. The number is limited by SQLITE_MAX_SCHEMA. */
    int result = sqlite3_prepare_v2(
        m_handle.get(), "SELECT type, name, tbl_name, sql FROM sqlite_schema", -1, &statement, nullptr);
    std::size_t found = 0;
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
        /* there can't be two of them, SQLite would have refused the second one */
        if (std::ranges::any_of(SearchSchema::objects, isSame)) {
            found++;
        }
        else if (
            !isSame(SearchSchema::statistics) &&
            !(minor_version > SearchSchema::minor_version && isLaterObject(type, name, table, sql))) {
            ret = QStringLiteral("unexpected %1 %2").arg(shown(type), shown(name));
            break;
        }
    }
    if (ret.isEmpty() && result != SQLITE_DONE) ret = QString::fromUtf8(sqlite3_errstr(result));
    if (ret.isEmpty() && found != std::size(SearchSchema::objects)) ret = QStringLiteral("a table is missing");
    sqlite3_finalize(statement);
    return ret;
}

bool SafeDatabase::failed() const { return m_file->failed; }

void SafeDatabase::fail(const char *reason) {
    if (!m_file->failed.exchange(true))
        qCCritical(lcMap).noquote() << "Can't search in" << m_file->path + ":" << reason;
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
    if (sqlite3_prepare_v3(handle, sql, -1, SQLITE_PREPARE_PERSISTENT, &m_statement, nullptr) != SQLITE_OK)
        database.fail(sqlite3_errmsg(handle));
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
    if (m_statement) sqlite3_bind_int64(m_statement, parameter, value);
    return *this;
}

SafeDatabase::Query &SafeDatabase::Query::bind(int parameter, const QString &value) {
    const QByteArray text = value.toUtf8();
    if (m_statement)
        sqlite3_bind_text(m_statement, parameter, text.constData(), static_cast<int>(text.size()), SQLITE_TRANSIENT);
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
    else if (!m_complete && (result & 0xff) != SQLITE_INTERRUPT)
        m_database.fail(sqlite3_errstr(result));
    return false;
}

bool SafeDatabase::Query::isNull(int column) const { return sqlite3_column_type(m_statement, column) == SQLITE_NULL; }

qint64 SafeDatabase::Query::integer(int column) const { return sqlite3_column_int64(m_statement, column); }

QString SafeDatabase::Query::text(int column) const {
    const std::string_view text = text_of(m_statement, column);
    m_text_size += text.size();
    return QString::fromUtf8(text);
}

std::span<const unsigned char> SafeDatabase::Query::blob(int column) const {
    const void *data = sqlite3_column_blob(m_statement, column);
    if (!data) return {};
    return {
        static_cast<const unsigned char *>(data), static_cast<std::size_t>(sqlite3_column_bytes(m_statement, column))};
}
