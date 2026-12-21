#pragma once

#ifdef __cplusplus
extern "C" {
#endif

    /**
     * @brief Get the id of a country for the C code of maptool
     *
     * @param code ISO 3166-1 alpha 2, in upper or lower case
     * @return ISO 3166-1 numeric, 0 if there is no such country
     */
    int country_id_from_iso2(const char *code);

#ifdef __cplusplus
}
#endif
