# SQLite

[SQLite](https://sqlite.org) reads the search index of a map package (`search.sqlite`). `safe_database.cpp` in the folder above is the only code of Navit that uses it. `-DNAVIT_ENABLE_PACKAGE_SEARCH=OFF` builds Navit without it.

| | |
| --- | --- |
| Version | 3.55.0 |
| Source | `https://sqlite.org/2026/sqlite-amalgamation-3550000.zip`, only `sqlite3.c` and `sqlite3.h` of it, without a change |
| SHA3-256 | `d1ae05ff834bde94ce8d795034d3727ea12fae09711b96703539ba580b824214`, as on the [download page](https://sqlite.org/download.html) |
| Licence | [Public domain](https://sqlite.org/copyright.html). It can be combined with everything, and no text has to be shipped with it. |

`CMakeLists.txt` says why each option is set. It is a library of its own, so that the options, the missing warnings and the hidden symbols are only for these files. The SQLite of the system isn't used: the options are a part of the protection against damaged files, and the system may not have FTS5.

## Another SQLite in the same process

Qt, a plugin of the system or a graphics driver can load `libsqlite3`. Then there would be two libraries with the same functions, and Linux and Android would use the first one for both. So the functions of this one are hidden, and only what is linked with it can call them. `test_safe_database` checks that with a small library (`sqliteIsHidden`). To look at a file:

    nm -D --defined-only libmap_….so | grep sqlite3     # Linux and Android, nothing should be found
    objdump -p libmap_….dll | grep -i sqlite            # Windows

## A new version

1. Download it, compare the SHA3-256 (`openssl dgst -sha3-256`) with the download page, and replace both files and the table above.
2. Read the release notes for new limits and settings that are made for files from strangers ([Defense Against The Dark Arts](https://sqlite.org/security.html)).
3. `test_safe_database` checks that FTS5 still makes the same internal tables. If it doesn't, `search_schema.h` has to allow both: people have packages of the older one.
4. Run it with `NAVIT_TEST_SEARCH_INDEX` and `NAVIT_TEST_FUZZ_SECONDS`, see `tests/data/README.md`.
