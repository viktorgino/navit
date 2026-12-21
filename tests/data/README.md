# Test Map Fixtures

## `sample_test.bin`

- **License:** CC0-1.0 (synthetic fixture created solely for automated unit tests)
- **Size:** 338 bytes (uncompressed `ZIP_STORED` Navit binfile archive)
- **Projection:** Navit Mercator (`projection_mg`)
- **Index bounds:** `(1280000, 6120000)` to `(1300000, 6140000)` (approx. Munich area)
- **Archive members:**
  - `t0000` (5-byte name):
    - `type_street_1_city` — 2 coords `(1288000, 6129000)`, `(1288500, 6129500)`, `attr_label = "Test Street"`
    - `type_poi_charging_station` — 1 coord `(1288250, 6129250)`, `attr_label = "Test EV Charger"`
  - `index` (5-byte name):
    - `type_submap` — order `0..18`, `attr_zipfile_ref = 0` referencing `t0000`
- **Purpose:** Deterministic smoke and regression testing of `map_binfile` loading, item iteration, and attribute decoding without external OSM downloads.
