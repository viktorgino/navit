#include "linguistics.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <QString>

#include "core/c_memory.h"

/* To have linguistics_casefold(linguistics_expand_special(s,i)) equal to
 * linguistics_expand_special(linguistics_casefold(s),i), please always specify here lower case expansions for special
 * letters not having case variants (like german ß).*/
static const char *const special[][3] = {
    /* Capital Diacritics */
    /* ¨ Diaresis */
    {"Ä", "A", "AE"},
    {"Ë", "E"},
    {"Ï", "I"},
    {"Ö", "O", "OE"},
    {"Ü", "U", "UE"},
    {"Ÿ", "Y"},
    /* ˝ Double Acute Accent */
    {"Ő", "O", "Ö"},
    {"Ű", "U", "Ü"},
    /* ´ Acute Accent */
    {"Á", "A"},
    {"Ć", "C"},
    {"É", "E"},
    {"Í", "I"},
    {"Ĺ", "L"},
    {"Ń", "N"},
    {"Ó", "O"},
    {"Ŕ", "R"},
    {"Ś", "S"},
    {"Ú", "U"},
    {"Ý", "Y"},
    {"Ź", "Z"},
    /* ˛ Ogonek (nosinė) */
    {"Ą", "A"},
    {"Ę", "E"},
    {"Į", "I"},
    {"Ų", "U"},
    /* ˙ Dot */
    {"Ċ", "C"},
    {"Ė", "E"},
    {"Ġ", "G"},
    {"İ", "I"},
    {"Ŀ", "L"},
    {"Ż", "Z"},
    /* – Stroke */
    {"Đ", "D", "DJ"}, /* Croatian Dj, not to be confused with the similar-looking Icelandic Eth */
    {"Ħ", "H"},
    {"Ł", "L"},
    {"Ŧ", "T"},
    /* ˚ Ring */
    {"Å", "A", "AA"},
    {"Ů", "U"},
    /* ˇ Caron (haček, paukščiukas) */
    {"Č", "C"},
    {"Ď", "D"},
    {"Ě", "E"},
    {"Ľ", "L"},
    {"Ň", "N"},
    {"Ř", "R"},
    {"Š", "S"},
    {"Ť", "T"},
    {"Ž", "Z"},
    /* / Slash */
    {"Ø", "O", "OE"},
    /* ¯ Macron */
    {"Ā", "A", "AA"},
    {"Ē", "E", "EE"},
    {"Ī", "I", "II"},
    {"Ō", "O", "OO"},
    {"Ū", "U", "UU"},
    /* ˘ Brevis */
    {"Ă", "A"},
    {"Ĕ", "E"},
    {"Ğ", "G"},
    {"Ĭ", "I"},
    {"Ŏ", "O"},
    {"Ŭ", "U"},
    /* ^ Circumflex */
    {"Â", "A"},
    {"Ĉ", "C"},
    {"Ê", "E"},
    {"Ĝ", "G"},
    {"Ĥ", "H"},
    {"Î", "I"},
    {"Ĵ", "J"},
    {"Ô", "O"},
    {"Ŝ", "S"},
    {"Û", "U"},
    {"Ŵ", "W"},
    {"Ŷ", "Y"},
    /* ¸ Cedilla */
    {"Ç", "C"},
    {"Ģ", "G", "GJ"},
    {"Ķ", "K", "KJ"},
    {"Ļ", "L", "LJ"},
    {"Ņ", "N", "NJ"},
    {"Ŗ", "R"},
    {"Ş", "S"},
    {"Ţ", "T"},
    /* ~ Tilde */
    {"Ã", "A"},
    {"Ĩ", "I"},
    {"Ñ", "N"},
    {"Õ", "O"},
    {"Ũ", "U"},
    /* ` Grave */
    {"À", "A"},
    {"È", "E"},
    {"Ì", "I"},
    {"Ò", "O"},
    {"Ù", "U"},
    /* ligatures */
    {"Æ", "A", "AE"},
    {"Ĳ", "IJ"},
    {"Œ", "O", "OE"},
    /* special letters */
    {"Ð", "D", "DH"}, /* Icelandic Eth, not to be confused with the similar-looking Croatian Dj */
    {"Ŋ", "N", "NG"},
    {"Þ", "T", "TH"},
    /* Small Diacritics */
    /* ¨ Diaresis */
    {"ä", "a", "ae"},
    {"ë", "e"},
    {"ï", "i"},
    {"ö", "o", "oe"},
    {"ü", "u", "ue"},
    {"ÿ", "y"},
    /* ˝ Double Acute Accent */
    {"ő", "o", "ö"},
    {"ű", "u", "ü"},
    /* ´ Acute Accent */
    {"á", "a"},
    {"ć", "c"},
    {"é", "e"},
    {"í", "i"},
    {"ĺ", "l"},
    {"ń", "n"},
    {"ó", "o"},
    {"ŕ", "r"},
    {"ś", "s"},
    {"ú", "u"},
    {"ý", "y"},
    {"ź", "z"},
    /* ˛ Ogonek (nosinė) */
    {"ą", "a"},
    {"ę", "e"},
    {"į", "i"},
    {"ų", "u"},
    /* ˙ Dot (and dotless i) */
    {"ċ", "c"},
    {"ė", "e"},
    {"ġ", "g"},
    {"ı", "i"},
    {"ŀ", "l"},
    {"ż", "z"},
    /* – Stroke */
    {"đ", "d", "dj"},
    {"ħ", "h"},
    {"ł", "l"},
    {"ŧ", "t"},
    /* ˚ Ring */
    {"å", "a", "aa"},
    {"ů", "u"},
    /* ˇ Caron (haček, paukščiukas) */
    {"č", "c"},
    {"ď", "d"},
    {"ě", "e"},
    {"ľ", "l"},
    {"ň", "n"},
    {"ř", "r"},
    {"š", "s"},
    {"ť", "t"},
    {"ž", "z"},
    /* / Slash */
    {"ø", "o", "oe"},
    /* Macron */
    {"ā", "a", "aa"},
    {"ē", "e", "ee"},
    {"ī", "i", "ii"},
    {"ō", "o", "oo"},
    {"ū", "u", "uu"},
    /* ˘ Brevis */
    {"ă", "a"},
    {"ĕ", "e"},
    {"ğ", "g"},
    {"ĭ", "i"},
    {"ŏ", "o"},
    {"ŭ", "u"},
    /* ^ Circumflex */
    {"â", "a"},
    {"ĉ", "c"},
    {"ê", "e"},
    {"ĝ", "g"},
    {"ĥ", "h"},
    {"î", "i"},
    {"ĵ", "j"},
    {"ô", "o"},
    {"ŝ", "s"},
    {"û", "u"},
    {"ŵ", "w"},
    {"ŷ", "y"},
    /* ¸ Cedilla */
    {"ç", "c"},
    {"ģ", "g", "gj"},
    {"ķ", "k", "kj"},
    {"ļ", "l", "lj"},
    {"ņ", "n", "nj"},
    {"ŗ", "r"},
    {"ş", "s"},
    {"ţ", "t"},
    /* ~ Tilde */
    {"ã", "a"},
    {"ĩ", "i"},
    {"õ", "o"},
    {"ñ", "n"},
    {"ũ", "u"},
    /* ` Grave */
    {"à", "a"},
    {"è", "e"},
    {"ì", "i"},
    {"ò", "o"},
    {"ù", "u"},
    /* ligatures */
    {"æ", "a", "ae"},
    {"ĳ", "ij"},
    {"œ", "o", "oe"},
    {"ß", "s", "ss"},
    /* special letters */
    {"ð", "d", "dh"},
    {"ŋ", "n", "ng"},
    {"þ", "t", "th"},

    /* Cyrillic capital */
    {"Ё", "Е"},
    {"І", "I"},
    {"Ї", "I"},
    {"Ў", "У"},
    {"Є", "Е", "Э"},
    {"Ґ", "Г"},
    {"Ѓ", "Г"},
    {"Ђ", "Д"},
    {"Ќ", "К"},
    {"Љ", "Л", "ЛЬ"},
    {"Њ", "Н", "НЬ"},
    {"Џ", "Ц"},

    /* Cyrillic small */
    {"ё", "е"},
    {"і", "i"},
    {"ї", "i"},
    {"ў", "у"},
    {"є", "е", "э"},
    {"ґ", "г"},
    {"ѓ", "г"},
    {"ђ", "д"},
    {"ќ", "к"},
    {"љ", "л", "ль"},
    {"њ", "н", "нь"},
    {"џ", "ц"},

};

/* Array of strings for case conversion
 * Even elements of array are strings of upper-case letters
 * Odd elements of array are strings of lower-case letters, in the order corresponding to directly preceeding even
 * element.
 *
 * The search index of the maps is sorted by strings that were converted with these characters. That's why Unicode's
 * complete case conversion can't be used.
 */
static const std::string_view upperlower[] = {
    /*Latin diacritics*/
    "ÄËÏÖÜŸŐŰÁĆÉÍĹŃÓŔŚÚÝŹĄĘĮŲĊĖĠİĿŻĐĦŁŦÅŮČĎĚĽŇŘŠŤŽØĀĒĪŌŪĂĔĞĬŎŬÂĈÊĜĤÎĴÔŜÛŴŶÇĢĶĻŅŖŞŢÃĨÑÕŨÀÈÌÒÙÆĲŒÐŊÞ",
    "äëïöüÿőűáćéíĺńóŕśúýźąęįųċėġıŀżđħłŧåůčďěľňřšťžøāēīōūăĕğĭŏŭâĉêĝĥîĵôŝûŵŷçģķļņŗşţãĩõñũàèìòùæĳœðŋþ",
    /*Cyrillic*/
    "АБВГҐЃДЂЕЄЁЖЗИЙКЌЛЉМНЊОПРСТУФХЦЏЧШЩЪЫЬЭЮЯІЇЎ", "абвгґѓдђеєёжзийкќлљмнњопрстуфхцџчшщъыьэюяіїў"};

namespace {

/** Get the first character of a string that isn't empty */
std::string_view first_character(std::string_view text) {
    size_t length = 1;
    while (length < text.size() && (static_cast<unsigned char>(text[length]) & 0xc0) == 0x80) length++;
    return text.substr(0, length);
}

bool is_ascii(char character) { return !(character & 0x80); }

const std::unordered_map<std::string_view, std::string_view> &lower_case() {
    static const auto characters = [] {
        std::unordered_map<std::string_view, std::string_view> ret;
        for (size_t i = 0; i < std::size(upperlower); i += 2) {
            std::string_view upper = upperlower[i], lower = upperlower[i + 1];
            while (!upper.empty() && !lower.empty()) {
                const std::string_view from = first_character(upper), to = first_character(lower);
                ret.emplace(from, to);
                upper.remove_prefix(from.size());
                lower.remove_prefix(to.size());
            }
        }
        return ret;
    }();
    return characters;
}

/** Get the replacements for a character: itself, one letter, several letters. The last two can be nullptr */
const char *const *find_special(std::string_view character) {
    static const auto characters = [] {
        std::unordered_map<std::string_view, const char *const *> ret;
        for (const auto &replacements : special) ret.insert_or_assign(replacements[0], replacements);
        return ret;
    }();
    const auto found = characters.find(character);
    return found == characters.end() ? nullptr : found->second;
}

/** Whether there are combining diacritical marks (U+0300 to U+036F), like in the names that macOS uses */
bool has_combining_marks(std::string_view text) { return text.find_first_of("\xcc\xcd") != text.npos; }

std::string casefold(std::string_view text) {
    QByteArray composed;
    if (has_combining_marks(text)) {
        composed = QString::fromUtf8(text.data(), text.size()).normalized(QString::NormalizationForm_C).toUtf8();
        text = {composed.constData(), size_t(composed.size())};
    }
    std::string ret;
    ret.reserve(text.size());
    while (!text.empty()) {
        if (is_ascii(text.front())) {
            const char character = text.front();
            ret += character >= 'A' && character <= 'Z' ? char(character - 'A' + 'a') : character;
            text.remove_prefix(1);
            continue;
        }
        const std::string_view character = first_character(text);
        const auto lower = lower_case().find(character);
        ret += lower == lower_case().end() ? character : lower->second;
        text.remove_prefix(character.size());
    }
    return ret;
}

/** @return Whether something has been replaced */
bool expand_special(std::string_view text, int mode, std::string &expanded) {
    bool found = false;
    expanded.clear();
    while (!text.empty()) {
        const std::string_view character = first_character(text);
        const char *const *replacements = character.size() > 1 ? find_special(character) : nullptr;
        if (replacements && replacements[mode]) {
            expanded += replacements[mode];
            found = true;
        }
        else
            expanded += character;
        text.remove_prefix(character.size());
    }
    return found;
}

const char *next_word(const char *text) {
    text += std::strcspn(text, LINGUISTICS_WORD_SEPARATORS_ASCII);
    return text[0] && text[1] ? text + 1 : nullptr;
}

/** @return 0 if a word matches, otherwise the result for the last one */
int compare_words(const char *text, const char *search, size_t search_length, int mode) {
    int ret = 0;
    for (const char *word = text; word; word = next_word(word)) {
        ret = mode & linguistics_cmp_partial ? std::strncmp(word, search, search_length) : std::strcmp(word, search);
        if (!ret || !(mode & linguistics_cmp_words)) break;
    }
    return ret;
}

std::vector<std::string_view> split_words(std::string_view text) {
    std::vector<std::string_view> ret;
    while (!text.empty()) {
        const size_t length = std::min(text.find_first_of(LINGUISTICS_WORD_SEPARATORS_ASCII), text.size());
        if (length) ret.push_back(text.substr(0, length));
        text.remove_prefix(std::min(length + 1, text.size()));
    }
    return ret;
}

bool is_direction(std::string_view word) {
    static constexpr std::string_view directions[] = {
        "n",     "e",    "s",     "w",    "ne",        "nw",        "se",        "sw",
        "north", "east", "south", "west", "northeast", "northwest", "southeast", "southwest"};
    return std::ranges::find(directions, word) != std::end(directions);
}

/** Whether the words are the same, except for directions that one of the names has in front or at the end */
bool same_name(std::string_view text1, std::string_view text2) {
    std::vector<std::string_view> longer = split_words(text1), shorter = split_words(text2);
    if (longer.size() < shorter.size()) std::swap(longer, shorter);
    if (longer.size() == shorter.size()) return longer == shorter;
    if (std::ranges::all_of(shorter, is_direction)) return false;
    for (auto start = longer.begin(); longer.end() - start >= std::ssize(shorter); ++start) {
        const auto end = start + std::ssize(shorter);
        if (std::equal(start, end, shorter.begin()) && std::all_of(end, longer.end(), is_direction)) return true;
        if (!is_direction(*start)) break;
    }
    return false;
}

}  // namespace

/**
 * @brief Prepare an utf-8 string for case insensitive comparison.
 * @param in String to prepeare.
 * @return String prepared for case insensitive search. Result shoud be c_free()d after use.
 */
char *linguistics_casefold(const char *in) { return c_string(casefold(in)); }

/**
 * @brief Compare two strings, trying to replace special characters (e.g. umlauts) in first string with plain letters.
 *
 * @param s1 First string to process, for example, an item name from the map. Will be linguistics_casefold()ed before
 * comparison.
 * @param s2 Second string to process, usually user supplied search string. Should be linguistics_casefold()ed before
 * calling this function.
 * @param mode set to composition of linguistics_cmp_mode flags to have s1 linguistics_expand_special()ed, allow matches
 * shorter than whole s1, or
 * @param let matches start from any word boundary within s1
 * @returns 0 when strings are equal
 */
int linguistics_compare(const char *s1, const char *s2, int mode) {
    /* The order of casefold() and expand_special() doesn't matter, see the table */
    const std::string text = casefold(s1);
    const size_t length = std::strlen(s2);
    int ret = compare_words(text.c_str(), s2, length, mode);
    if (!(mode & linguistics_cmp_expand)) return ret;
    std::string expanded;
    for (int i = 1; ret && i < 3; i++)
        if (expand_special(text, i, expanded)) ret = compare_words(expanded.c_str(), s2, length, mode);
    return ret;
}

/**
 * @brief Find out whether two names mean the same street
 *
 * House numbers have the name of their street, but often without its direction, like "Alamo Place" for "East Alamo
 * Place". Other additional words mean another street, like "Alte Hauptstraße" and "Hauptstraße".
 *
 * @return Whether the names are the same, except for directions, the case, special characters and the word separators
 */
int linguistics_name_match(const char *s1, const char *s2) {
    if (!s1 || !s2) return 0;
    if (!std::strcmp(s1, s2)) return 1;
    const std::string text1 = casefold(s1), text2 = casefold(s2);
    if (same_name(text1, text2)) return 1;
    std::string expanded1, expanded2;
    for (int i = 1; i < 3; i++) {
        const bool found1 = expand_special(text1, i, expanded1), found2 = expand_special(text2, i, expanded2);
        if ((found1 || found2) && same_name(expanded1, expanded2)) return 1;
    }
    return 0;
}

/**
 * @brief Replace special characters in string (e.g. umlauts) with plain letters.
 * This is useful e.g. to canonicalize a string for comparison.
 *
 * @param str string to process
 * @param mode Replacement mode. 0=do nothing, 1=replace with single
 * UTF character, 2=replace with multiple letters if the commonly used
 * replacement has multitple letter (e.g. a-umlaut -> ae)
 * @returns copy of string, with characters replaced. nullptr if there was nothing to replace and the mode isn't 0
 */
char *linguistics_expand_special(const char *str, int mode) {
    if (!mode) return c_string(str);
    std::string expanded;
    return expand_special(str, mode, expanded) ? c_string(expanded) : nullptr;
}

char *linguistics_next_word(char *str) { return const_cast<char *>(next_word(str)); }

int linguistics_search(const char *str) {
    for (const char *ignored : {"str", "str.", "strasse", "weg"})
        if (!qstricmp(str, ignored)) return 0;
    return 1;
}
