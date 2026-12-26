# Monocypher

[Monocypher](https://monocypher.org) checks who has made a map package or the list of all maps. `core/signature.cpp` is the only code of Navit that uses it, with one function: `crypto_ed25519_check()`. That is Ed25519 as in RFC 8032, which other tools such as OpenSSL can make. The function `crypto_eddsa_check()` is something else, it uses BLAKE2b.

| | |
| --- | --- |
| Version | 4.0.3 |
| Source | `https://monocypher.org/download/monocypher-4.0.3.tar.gz`: `monocypher.c` and `monocypher.h` from `src`, `monocypher-ed25519.c` and `monocypher-ed25519.h` from `src/optional`, and `LICENCE.md`. Nothing is changed. |
| SHA-512 | `40904ada5c7ee4f7741733e38b69a30a4b0561cbffba5ffe7c2dce16136d540251ec0d9056ff606510d3b5b708fb8a40db7e0870d4a0b2dc17ba2bfb880f8965`, as in `monocypher-4.0.3.tar.gz.sha512` beside it |
| SHA-256 | `8cc9bc341a66249016db9bd70e9142d8d0aef9945973744b1ac05dbc55d8ee66`, as GitHub shows it for the same file of the release |
| Licence | BSD with 2 clauses or CC0-1.0, see `LICENCE.md`. Both can be combined with the GPLv2. |

It is only built if Navit can install maps, see `NAVIT_ENABLE_DOWNLOADS` in `docs/development/building.rst`.

## A new version

1. Download it, compare the SHA-512 with the file on its website and the SHA-256 with the release on GitHub, and replace the files and the table above.
2. Read `CHANGELOG.md` of the new version.
3. `test_map_catalog` checks the examples of RFC 8032, and some that have to be refused.
