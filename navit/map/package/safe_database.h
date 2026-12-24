#pragma once

#include <chrono>
#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>

#include <QString>

#include "core/place_index.h"

struct sqlite3;
struct sqlite3_stmt;

/**
 * @brief A connection to the search index of a map package, which can come from anybody
 *
 * The file is only read: nothing is written beside it, and what is beside it isn't used. It is refused if it has other
 * tables than the ones of search_schema.h. Damage inside of the tables is only noticed when it is read. SQLite is made
 * for such files, and everything has a limit: the rows, the time, the size of a value and the memory.
 *
 * All connections of the program share the memory (64 MB), and each one keeps about 1 MB. So there should be a few for
 * each file, and not one for each search.
 *
 * It belongs to one thread at a time. For another one there is reopen(), several can read the same file.
 *
 * Opening and all queries read from the disk.
 */
class SafeDatabase {
   public:
    /**
     * @param[out] error Why the file can't be used, for the user. What exactly is wrong is for the people who make
     * packages, so it is only logged with the level "info". **It is empty if the file may be all right:** the caller
     * has stopped it, it took too long, or there wasn't enough memory. The next try may work then.
     * @param stop Opening takes some milliseconds, but a disk can be slow, and a file can be made to be slow. There is
     * also a limit of 2 s. What was read until then is in the memory of the system, so the next try gets further.
     * @return `nullptr` if it can't be used
     */
    static std::unique_ptr<SafeDatabase> open(const QString &path, QString &error, const SearchStop &stop = {});
    /** @brief Open the same file once more, it fails together with this one. Any thread can do this. */
    std::unique_ptr<SafeDatabase> reopen(QString &error, const SearchStop &stop = {}) const;
    ~SafeDatabase();
    SafeDatabase(const SafeDatabase &) = delete;
    SafeDatabase &operator=(const SafeDatabase &) = delete;

    struct Limits {
        int rows = 10000;
        std::chrono::milliseconds time{200};
        /** All texts together, in bytes of the file */
        std::size_t text = 8'000'000;
    };
    /**
     * @brief A question, its rows are read one after the other
     *
     * Only one row exists at a time. The connection has to exist longer. Several queries can be read at the same time.
     */
    class Query {
       public:
        ~Query();
        Query(const Query &) = delete;
        Query &operator=(const Query &) = delete;

        /** @param parameter From 1 on, as for `?1` */
        Query &bind(int parameter, qint64 value);
        Query &bind(int parameter, const QString &value);

        /** @return `false` if there are no more rows, or if it had to stop */
        bool next();
        /** Whether there was nothing more to read when next() returned `false`. Otherwise it was the caller who stopped
         * it, a limit or an error. */
        bool isComplete() const { return m_complete; }

        /* The columns of the row, from 0 on. A value of another type is converted, so this can't fail. */
        bool isNull(int column) const;
        qint64 integer(int column) const;
        QString text(int column) const;
        /** Only exists until next() is called again */
        std::span<const unsigned char> blob(int column) const;

       private:
        friend class SafeDatabase;
        Query(SafeDatabase &database, const char *sql, const SearchStop &stop, const Limits &limits);
        /** Look at the result for a parameter: without it, this would be another question */
        Query &bound(int result);

        SafeDatabase &m_database;
        sqlite3_stmt *m_statement; /**< `nullptr` if there is no answer */
        SearchStop m_stop;
        int m_rows_left;
        const std::size_t m_max_text_size;
        mutable std::size_t m_text_size = 0;
        bool m_complete = false;
    };
    /**
     * @brief Ask for something
     *
     * @param sql The statement is kept for the next time, so it has to be always the same one. Everything that changes
     * has to be a parameter. It can only read tables, and `count()` isn't allowed: SQLite counts the rows of a table in
     * one step that can't be stopped. `sum(1)` can be.
     * @param stop Is also looked at while SQLite searches. The limits are for this query only. If the file was made to
     * be slow, it can take some tens of milliseconds until SQLite looks.
     */
    Query query(const char *sql, const SearchStop &stop, const Limits &limits) { return {*this, sql, stop, limits}; }
    Query query(const char *sql, const SearchStop &stop = {}) { return query(sql, stop, Limits()); }

    /** @brief Whether something couldn't be read, by any connection to the file. It is logged once, and then there are
     * no answers any more. A query that was stopped or had not enough memory doesn't count, the next one may work. */
    bool failed() const;
    /** @brief The same for who has found something that can't be right
     * @param reason For the log */
    void fail(const char *reason);

    /**
     * @brief Read all of the file and look for damage, for example after it was copied
     *
     * @return Also `false` if it was stopped or if there wasn't enough memory
     */
    bool isIntact(const SearchStop &stop = {});

   private:
    struct File;
    struct Close {
        void operator()(sqlite3 *handle) const;
    };

    std::shared_ptr<File> m_file;
    std::unique_ptr<sqlite3, Close> m_handle;
    /** The statements that aren't in use, by their text */
    std::unordered_multimap<std::string, sqlite3_stmt *> m_idle;
    /** The one of the query that is running */
    const SearchStop *m_stop = nullptr;

    explicit SafeDatabase(std::shared_ptr<File> file);
    static std::unique_ptr<SafeDatabase> connect(std::shared_ptr<File> file, QString &error, const SearchStop &stop);
    /** @return Whether the file can be used. If not, `error` is the one of open(). */
    bool prepare(QString &error, const SearchStop &stop);
    /** @return What is wrong with the tables, empty if nothing is or if they couldn't be read
     * @param[out] result Of SQLite, `SQLITE_OK` if they could be read */
    QString checkSchema(int minor_version, int &result);
    /** @brief SQLite couldn't go on, `result` says why. This is only the fault of the file for some of the reasons. */
    void stopped(int result);
};
