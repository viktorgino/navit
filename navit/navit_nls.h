#ifndef NAVIT_NLS_H
#define NAVIT_NLS_H

#ifdef __cplusplus
extern "C" {
#endif

    /* The translations for the C code, see core/translations.h. The texts must not be freed */
    const char *navit_nls_gettext(const char *msgid);
    const char *navit_nls_ngettext(const char *msgid, const char *msgid_plural, unsigned long int n);

    /** Get the ISO 3166 code ("DE") of the country the user has selected in the system, NULL if there is none */
    const char *navit_nls_country(void);

    void navit_nls_main_init(void);

#define _(STRING) navit_nls_gettext(STRING)
#define gettext_noop(String) String
#define _n(STRING) gettext_noop(STRING)

#ifdef __cplusplus
}
#endif

#endif
