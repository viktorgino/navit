#include "linguistics.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <QString>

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

/** @return 0 if a word matches, otherwise the result for the last one */
int compare_words(std::string_view text, std::string_view search, int mode) {
    for (;;) {
        const int ret = (mode & linguistics_cmp_partial ? text.substr(0, search.size()) : text).compare(search);
        if (!ret || !(mode & linguistics_cmp_words)) return ret;
        const std::size_t separator = text.find_first_of(LINGUISTICS_WORD_SEPARATORS_ASCII);
        if (separator == text.npos || separator + 1 == text.size()) return ret;
        text.remove_prefix(separator + 1);
    }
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

std::string linguistics_casefold(std::string_view text) {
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

int linguistics_compare(std::string_view name, std::string_view search, int mode) {
    /* The order of linguistics_casefold() and expand_special() doesn't matter, see the table */
    const std::string text = linguistics_casefold(name);
    int ret = compare_words(text, search, mode);
    if (!(mode & linguistics_cmp_expand)) return ret;
    std::string expanded;
    for (int i = 1; ret && i < 3; i++)
        if (expand_special(text, i, expanded)) ret = compare_words(expanded, search, mode);
    return ret;
}

bool linguistics_name_match(std::string_view name1, std::string_view name2) {
    if (name1 == name2) return true;
    const std::string text1 = linguistics_casefold(name1), text2 = linguistics_casefold(name2);
    if (same_name(text1, text2)) return true;
    std::string expanded1, expanded2;
    for (int i = 1; i < 3; i++) {
        const bool found1 = expand_special(text1, i, expanded1), found2 = expand_special(text2, i, expanded2);
        if ((found1 || found2) && same_name(expanded1, expanded2)) return true;
    }
    return false;
}

std::optional<std::string> linguistics_expand_special(std::string_view text, int mode) {
    std::string expanded;
    if (!expand_special(text, mode, expanded)) return std::nullopt;
    return expanded;
}
