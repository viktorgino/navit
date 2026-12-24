#pragma once

#include <cstdlib>
#include <string>

#include <sqlite3.h>

#include <QByteArray>
#include <QFile>
#include <QString>
#include <QTest>

/** @brief Makes lists of house numbers, on its own and not with the code of Navit */
class HouseListWriter {
   public:
    /** Of the street, in millionths of a degree */
    HouseListWriter(qint64 lat, qint64 lng) : m_y(steps(lat)), m_x(steps(lng)) {}

    QByteArray data = QByteArray(1, 1);

    /**
     * @param number Like `12` or `12a`, anything else is written as a text
     * @param lat, lng In millionths of a degree
     * @param postcode Its place in the column `postcodes` from 1 on, 0 if there is none
     */
    HouseListWriter &add(
        const QByteArray &number, qint64 lat, qint64 lng, quint64 postcode = 0, bool estimated = false) {
        qsizetype digits = 0;
        while (digits < number.size() && number[digits] >= '0' && number[digits] <= '9') digits++;
        const QByteArray rest = number.mid(digits);
        const bool has_letter = rest.size() == 1 && QChar::isLetter(static_cast<uchar>(rest[0]));
        if (digits && (rest.isEmpty() || has_letter)) {
            const int value = number.left(digits).toInt();
            varint(quint64(value - m_last) * 4 + (estimated ? 2 : has_letter ? 1 : 0));
            m_last = value;
            data += rest;
        }
        else {
            varint(3);
            data += static_cast<char>(number.size());
            data += number;
        }
        zigzag(steps(lat) - m_y);
        zigzag(steps(lng) - m_x);
        m_y = steps(lat);
        m_x = steps(lng);
        varint(postcode);
        return *this;
    }
    void varint(quint64 value) {
        for (; value > 127; value /= 128) data += static_cast<char>(value % 128 + 128);
        data += static_cast<char>(value);
    }
    void zigzag(qint64 value) { varint(value < 0 ? quint64(-value) * 2 - 1 : quint64(value) * 2); }

   private:
    qint64 m_y, m_x;
    int m_last = 0;

    static qint64 steps(qint64 position) {
        const std::lldiv_t parts = std::lldiv(position, 10);
        return parts.rem < 0 ? parts.quot - 1 : parts.quot;
    }
};

/** @brief Makes the search index of a map package, with the SQLite of Navit. All places are invented. */
namespace SearchFile {

/** @return The statements of the format, see data/README.md */
inline QByteArray schema() {
    QFile file(NAVIT_TEST_DATA_DIR "/search/schema.sql");
    return file.open(QIODevice::ReadOnly) ? file.readAll().replace("\r\n", "\n") : QByteArray();
}

/** At least a row in each table, and enough of some so that they need several pages */
inline QByteArray rows() {
    const QByteArray list = HouseListWriter(48'100'000, -11'500'000)
                                .add("1", 48'100'100, -11'500'200, 1)
                                .add("3a", 48'100'200, -11'500'100, 2)
                                .add("Mill House", 48'100'300, -11'500'000)
                                .data;
    return "insert into meta values('region','xx-one'),('build','2026110101'),('normaliser','1'),('detail.1','phone');"
           "insert into kind "
           "values(1,'town_label','place=town'),(2,'poi_fuel','amenity=fuel'),(3,'','amenity=dentist');"
           "insert into area values(1,'Testland',2,null,'XX');"
           "insert into place values(1,'Neustadt',1,null,1,20000,null,48100000,-11500000,1,4),"
           "(2,'Altdorf',1,1,1,500,'12345',48200000,-11600000,2,8);"
           "insert into street values(1,'Mühlweg',1,null,48100000,-11500000);"
           "insert into street_way values(100,1);"
           "insert into house values(1,'12345|12346',x'" +
           list.toHex() +
           "');"
           "insert into house_cell values(7,1);"
           "insert into postcode values('12345',null,2,48200000,-11600000);"
           "with recursive n(i) as (select 1 union all select i+1 from n where i<2000) insert into poi "
           "select i,'Shop '||i,2+i%2,1,null,1,48100000+i,-11500000-i,i/10,4*i from n;"
           "with recursive n(i) as (select 1 union all select i+1 from n where i<2000) insert into detail "
           "select i,1,'+44 '||(i*7919) from n;"
           "insert into name values(4,'en','New Town');"
           "insert into words(rowid,text) values(4,'neustadt new town'),(8,'altdorf neustadt'),(5,'muhlweg neustadt');"
           "with recursive n(i) as (select 1 union all select i+1 from n where i<2000) insert into words(rowid,text) "
           "select 4*i+2,'shop '||i||' neustadt' from n;"
           "analyze;";
}

/** @brief Run statements on a file, it is made if it doesn't exist */
inline void run(const QString &path, const QByteArray &sql) {
    sqlite3 *handle = nullptr;
    QCOMPARE(sqlite3_open(path.toUtf8().constData(), &handle), SQLITE_OK);
    char *message = nullptr;
    sqlite3_exec(handle, sql.constData(), nullptr, nullptr, &message);
    const std::string error = message ? message : "";
    sqlite3_free(message);
    QCOMPARE(sqlite3_close(handle), SQLITE_OK);
    QVERIFY2(error.empty(), error.c_str());
}

/**
 * @brief Replace the rows of a table by ones that never end
 *
 * There are only a few more pages, but each one leads to the next one 400 times.
 */
inline void makeEndless(const QString &path, const char *table) {
    sqlite3 *handle = nullptr;
    QCOMPARE(sqlite3_open(path.toUtf8().constData(), &handle), SQLITE_OK);
    sqlite3_stmt *statement = nullptr;
    sqlite3_prepare_v2(handle, "select rootpage from sqlite_schema where name=?1", -1, &statement, nullptr);
    sqlite3_bind_text(statement, 1, table, -1, SQLITE_STATIC);
    const qsizetype root = sqlite3_step(statement) == SQLITE_ROW ? sqlite3_column_int(statement, 0) : 0;
    sqlite3_finalize(statement);
    sqlite3_close(handle);
    QVERIFY(root > 1);

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadWrite));
    QByteArray data = file.readAll();
    constexpr qsizetype page_size = 4096;
    const auto number = [](qsizetype value, int bytes) {
        QByteArray ret;
        while (bytes--) ret += static_cast<char>(value >> (8 * bytes));
        return ret;
    };
    const auto page = [&](qsizetype child) {
        constexpr int cells = 400;
        constexpr qsizetype first = page_size - 5 * cells;
        QByteArray places, content;
        for (int i = 0; i < cells; i++) {
            places += number(first + 5 * i, 2);
            content += number(child, 4) + static_cast<char>(i % 127);
        }
        const QByteArray start = QByteArray(1, 5) + number(0, 2) + number(cells, 2) + number(first, 2) +
                                 QByteArray(1, 0) + number(child, 4) + places;
        return start + QByteArray(first - start.size(), 0) + content;
    };
    QByteArray old = data.mid((root - 1) * page_size, page_size);
    qsizetype last = data.size() / page_size;
    qsizetype child = 0;
    if (old[0] == 5) {
        for (int i = 8; i < 12; i++) child = child * 256 + static_cast<uchar>(old[i]);
    }
    else {
        data += old;
        child = ++last;
    }
    for (int level = 0; level < 8; level++) {
        data += page(child);
        child = ++last;
    }
    data.replace((root - 1) * page_size, page_size, page(child));
    data.replace(28, 4, number(last, 4));
    data.replace(92, 4, data.mid(24, 4));
    QVERIFY(file.seek(0));
    QCOMPARE(file.write(data), data.size());
}

/** @brief Write a new file with everything */
inline void write(const QString &path) {
    QFile::remove(path);
    run(path, "begin;" + schema() + rows() + "commit;");
}

}  // namespace SearchFile
