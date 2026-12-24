-- search.sqlite of a region package, format 1.0. Coordinates are WGS 84 in millionths of a degree.
PRAGMA application_id = 0x4E565351;            -- "NVSQ"
PRAGMA user_version = 1000;                    -- 1000 * major + minor
CREATE TABLE meta(key TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID;
CREATE TABLE kind(                             -- what a place or a point of interest is
  id INTEGER PRIMARY KEY, name TEXT NOT NULL,  -- item type, a name of item_def.h, '' if there is none
  tag TEXT NOT NULL, UNIQUE(name, tag));       -- tag of OpenStreetMap, like amenity=dentist
CREATE TABLE area(                             -- country, state, county, municipality
  id INTEGER PRIMARY KEY, name TEXT NOT NULL, level INTEGER NOT NULL,       -- admin_level of OpenStreetMap
  parent INTEGER, country TEXT);               -- ISO 3166-1 alpha-2, only for level 2
CREATE TABLE place(                            -- the most important one has the id 1
  id INTEGER PRIMARY KEY, name TEXT NOT NULL, kind INTEGER NOT NULL,
  town INTEGER,                                -- the town that a district or village belongs to
  area INTEGER, population INTEGER, postcode TEXT,
  lat INTEGER NOT NULL, lng INTEGER NOT NULL, cell INTEGER NOT NULL,
  osm INTEGER NOT NULL);                       -- 4 * id + 0 node, 1 way, 2 relation
CREATE INDEX place_cell ON place(cell);
CREATE TABLE street(                           -- all ways with the same name in the same place
  id INTEGER PRIMARY KEY, name TEXT NOT NULL, place INTEGER, postcode TEXT,
  lat INTEGER NOT NULL, lng INTEGER NOT NULL); -- on the street, near its middle
CREATE TABLE street_way(way INTEGER PRIMARY KEY, street INTEGER NOT NULL);  -- way id of OpenStreetMap
CREATE TABLE house(street INTEGER PRIMARY KEY, postcodes TEXT, list BLOB NOT NULL);
CREATE TABLE house_cell(cell INTEGER, street INTEGER, PRIMARY KEY(cell, street)) WITHOUT ROWID;  -- cells of 0.005 degrees
CREATE TABLE postcode(code TEXT PRIMARY KEY, shown TEXT, place INTEGER, lat INTEGER NOT NULL, lng INTEGER NOT NULL)
  WITHOUT ROWID;
CREATE TABLE poi(
  id INTEGER PRIMARY KEY, name TEXT, kind INTEGER NOT NULL, street INTEGER, house TEXT, place INTEGER,
  lat INTEGER NOT NULL, lng INTEGER NOT NULL, cell INTEGER NOT NULL, osm INTEGER NOT NULL);
CREATE INDEX poi_cell ON poi(cell, kind);
CREATE TABLE detail(poi INTEGER, key INTEGER, value TEXT NOT NULL, PRIMARY KEY(poi, key)) WITHOUT ROWID;
CREATE TABLE name(object INTEGER, lang TEXT, name TEXT NOT NULL, PRIMARY KEY(object, lang)) WITHOUT ROWID;
-- object = 4 * id + 0 place, 1 street, 2 point of interest, 3 area. The rowid of words is the same number
CREATE VIRTUAL TABLE words USING fts5(
  text, content='', columnsize=0, detail=none, prefix='2 3', tokenize='ascii');
-- ANALYZE adds the table sqlite_stat1. It is allowed, and it is the only table of SQLite that is
