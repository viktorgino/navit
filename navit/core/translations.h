#pragma once

#include <QString>
#include <QStringList>

/**
 * @brief The translations of the texts, from the files navit_<language>.qm
 *
 * They are made from the gettext catalogues in po/. The functions here and the ones of Qt (tr() in C++,
 * qsTr() in QML) use them. The functions are thread-safe with the exception of load().
 */
namespace Translations {

/**
 * @brief The languages the user prefers, for example "de_CH"
 *
 * It's $LC_ALL, $LC_MESSAGES or $LANG if one of them is set, otherwise the languages of the system.
 */
QStringList languages();

/**
 * @brief Load the translations for a language, they replace the ones that were loaded before
 *
 * @param language "de" is used for "de_CH" if that doesn't exist. Qt doesn't need to know the language
 * @param folder Where the files are, by default $NAVIT_LOCALEDIR and the folders relative to the application
 * @return Whether there are any. The original texts (English) are used otherwise.
 */
bool load(const QString &language, const QString &folder = QString());

/** Load the translations for the language of the user */
void loadForUser();

/** @return The ISO 3166 code ("DE") of the country the user has selected in the system, empty if there is none */
QString country();

/** @return The language that is loaded ("de_CH"), empty if there are no translations */
QString language();

/** @return Like language(), but with the country of the user: "fr_CA" if there is only "fr" for it */
QString languageOfUser();

/** @return Whether the texts are written from right to left, like the ones of Arabic and Hebrew. Qt asks for the same,
 * so that QGuiApplication::layoutDirection() fits to it. */
bool isRightToLeft();

/** Get the translation of a text, empty if there is none. The number selects the plural form. */
QString find(const char *text, int number = -1);

/** Get the translation of a text, or the text itself */
QString translate(const char *text);

/** Get the translation for a number, the number itself isn't inserted */
QString translate(const char *singular, const char *plural, int number);

}  // namespace Translations
