#pragma once

/**
 * @file
 * @brief What is in the search index of a map package (`search.sqlite`), in version 1.0 of its format
 *
 * A program that makes packages writes these tables, so a change here is a new version of the format.
 */

namespace SearchSchema {

constexpr int application_id = 0x4E565351; /**< "NVSQ" */
/* `user_version` is 1000 * major + minor */
constexpr int major_version = 1;
constexpr int minor_version = 0;

/** @brief A row of the table `sqlite_schema` */
struct Object {
    const char *type;
    const char *name;
    const char *table;
    const char *sql; /**< `nullptr` for an index that belongs to a UNIQUE of its table */
};

/** All of them have to be there. Comments and spaces can be different. */
constexpr Object objects[] = {
    {"table", "meta", "meta", "CREATE TABLE meta(key TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID"},
    {"table", "kind", "kind",
     "CREATE TABLE kind(id INTEGER PRIMARY KEY, name TEXT NOT NULL, tag TEXT NOT NULL, UNIQUE(name, tag))"},
    {"index", "sqlite_autoindex_kind_1", "kind", nullptr},
    {"table", "area", "area",
     "CREATE TABLE area(id INTEGER PRIMARY KEY, name TEXT NOT NULL, level INTEGER NOT NULL, parent INTEGER, "
     "country TEXT)"},
    {"table", "place", "place",
     "CREATE TABLE place(id INTEGER PRIMARY KEY, name TEXT NOT NULL, kind INTEGER NOT NULL, town INTEGER, "
     "area INTEGER, population INTEGER, postcode TEXT, lat INTEGER NOT NULL, lng INTEGER NOT NULL, "
     "cell INTEGER NOT NULL, osm INTEGER NOT NULL)"},
    {"index", "place_cell", "place", "CREATE INDEX place_cell ON place(cell)"},
    {"table", "street", "street",
     "CREATE TABLE street(id INTEGER PRIMARY KEY, name TEXT NOT NULL, place INTEGER, postcode TEXT, "
     "lat INTEGER NOT NULL, lng INTEGER NOT NULL)"},
    {"table", "street_way", "street_way", "CREATE TABLE street_way(way INTEGER PRIMARY KEY, street INTEGER NOT NULL)"},
    {"table", "house", "house", "CREATE TABLE house(street INTEGER PRIMARY KEY, postcodes TEXT, list BLOB NOT NULL)"},
    {"table", "house_cell", "house_cell",
     "CREATE TABLE house_cell(cell INTEGER, street INTEGER, PRIMARY KEY(cell, street)) WITHOUT ROWID"},
    {"table", "postcode", "postcode",
     "CREATE TABLE postcode(code TEXT PRIMARY KEY, shown TEXT, place INTEGER, lat INTEGER NOT NULL, "
     "lng INTEGER NOT NULL) WITHOUT ROWID"},
    {"table", "poi", "poi",
     "CREATE TABLE poi(id INTEGER PRIMARY KEY, name TEXT, kind INTEGER NOT NULL, street INTEGER, house TEXT, "
     "place INTEGER, lat INTEGER NOT NULL, lng INTEGER NOT NULL, cell INTEGER NOT NULL, osm INTEGER NOT NULL)"},
    {"index", "poi_cell", "poi", "CREATE INDEX poi_cell ON poi(cell, kind)"},
    {"table", "detail", "detail",
     "CREATE TABLE detail(poi INTEGER, key INTEGER, value TEXT NOT NULL, PRIMARY KEY(poi, key)) WITHOUT ROWID"},
    {"table", "name", "name",
     "CREATE TABLE name(object INTEGER, lang TEXT, name TEXT NOT NULL, PRIMARY KEY(object, lang)) WITHOUT ROWID"},
    {"table", "words", "words",
     "CREATE VIRTUAL TABLE words USING fts5(text, content='', columnsize=0, detail=none, prefix='2 3', "
     "tokenize='ascii')"},
    /* FTS5 makes these for the table `words`. They could change with its version, then both ways are right. */
    {"table", "words_data", "words_data", "CREATE TABLE 'words_data'(id INTEGER PRIMARY KEY, block BLOB)"},
    {"table", "words_idx", "words_idx",
     "CREATE TABLE 'words_idx'(segid, term, pgno, PRIMARY KEY(segid, term)) WITHOUT ROWID"},
    {"table", "words_config", "words_config", "CREATE TABLE 'words_config'(k PRIMARY KEY, v) WITHOUT ROWID"},
};

/** What ANALYZE writes. It may be missing. */
constexpr Object statistics = {"table", "sqlite_stat1", "sqlite_stat1", "CREATE TABLE sqlite_stat1(tbl,idx,stat)"};

/** All words with the number of rows that have them, only for the connection: `select term, doc from vocabulary` */
constexpr const char *vocabulary = "CREATE VIRTUAL TABLE temp.vocabulary USING fts5vocab(main, words, row)";

/** The list of the parts that the full-text index has, FTS5 always keeps it in this row */
constexpr const char *word_segments = "SELECT block FROM words_data WHERE id=10";

}  // namespace SearchSchema
