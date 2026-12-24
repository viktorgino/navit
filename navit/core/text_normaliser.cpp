#include "core/text_normaliser.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

#include <QChar>
#include <QString>

/* Everything here is a part of the format of the packages, see normaliser_version */

namespace {

/** So that the time is limited, no name is that long */
constexpr qsizetype max_length = 1'000;

/** Qt 6.5 and later know it. What Unicode says about a letter doesn't change after it was added. */
constexpr QChar::UnicodeVersion unicode_version = QChar::Unicode_15_0;

struct Range {
    char32_t first;
    char32_t last;
};

template <std::size_t size>
bool contains(const std::array<Range, size> &ranges, char32_t c) {
    const auto range = std::ranges::lower_bound(ranges, c, {}, &Range::last);
    return range != ranges.end() && range->first <= c;
}

/** Marks that can be left out when a word is written. Others belong to the word, like the vowels of Hindi and Thai. */
constexpr std::array accents = {
    Range{0x0300, 0x036F}, /* Latin, Greek and Cyrillic */
    Range{0x0483, 0x0489}, /* old Cyrillic */
    Range{0x0591, 0x05BD}, /* vowels and accents of Hebrew */
    Range{0x05BF, 0x05BF},   Range{0x05C1, 0x05C2}, Range{0x05C4, 0x05C5},
    Range{0x05C7, 0x05C7},   Range{0x064B, 0x0652}, /* short vowels of Arabic */
    Range{0x0670, 0x0670},   Range{0x1AB0, 0x1AFF}, /* more for Latin */
    Range{0x1DC0, 0x1DFF},   Range{0x20D0, 0x20FF}, /* around symbols, also around the numbers of some emoji */
    Range{0xFE00, 0xFE0F},   /* which form of a character is shown, for example the coloured one of an emoji */
    Range{0xFE20, 0xFE2F},   /* halves of accents */
    Range{0xE0100, 0xE01EF}, /* which form of a Chinese or Japanese character is shown */
};

/** The scripts of the languages without spaces between their words, and Korean */
constexpr std::array scripts_without_spaces = {
    Range{0x0E00, 0x0EFF},   /* Thai, Lao */
    Range{0x1000, 0x109F},   /* Burmese */
    Range{0x1780, 0x17FF},   /* Khmer */
    Range{0x2E80, 0x2FDF},   /* parts of Chinese characters */
    Range{0x3005, 0x3007},   /* repeats the character before it, a sign for "end", and a zero */
    Range{0x3040, 0x30FF},   /* Hiragana, Katakana */
    Range{0x31F0, 0x31FF},   /* small Katakana */
    Range{0x3400, 0x4DBF},   /* Chinese characters */
    Range{0x4E00, 0x9FFF},   /* most of them are here */
    Range{0xAA60, 0xAA7F},   /* more letters for Burmese */
    Range{0xAC00, 0xD7AF},   /* Korean */
    Range{0xF900, 0xFAFF},   /* Chinese characters */
    Range{0x20000, 0x3FFFF}, /* rare ones */
};

bool isApostrophe(char32_t c) {
    switch (c) {
        case U'\'':
        case U'`':
        case 0x2018: /* the opening and the closing quote */
        case 0x2019:
        case 0x201B:
        case 0x2032: /* the sign for feet and minutes */
        case 0x055A: /* Armenian */
        case 0x05F3: /* Hebrew */
            return true;
        default:
            return c >= 0x02B9 && c <= 0x02BF; /* the ones that are letters, for example in Hawaiian names */
    }
}

/**
 * Unicode doesn't take these letters apart, although people type the simple ones instead. They are small already. Qt
 * keeps the sharp s when it folds the case, Unicode replaces it.
 */
std::u32string_view replacement(char32_t c) {
    switch (c) {
        case U'ß':
            return U"ss";
        case U'ł':
            return U"l";
        case U'ø':
            return U"o";
        case U'đ':
        case U'ð':
            return U"d";
        case U'þ':
            return U"th";
        case U'æ':
            return U"ae";
        case U'œ':
            return U"oe";
        case U'ı':
            return U"i";
        case U'ħ':
            return U"h";
        case 0x0629: /* teh marbuta: heh */
            return U"\u0647";
        case 0x0649: /* alef maksura: yeh */
            return U"\u064A";
        case 0x0671: /* alef wasla: alef */
            return U"\u0627";
        default:
            return {};
    }
}

/** Replace what isn't a character, or a newer one than unicode_version */
QString knownCharacters(QStringView text) {
    /* half of a character in UTF-16 becomes a sign here */
    std::u32string characters = text.toString().toStdU32String();
    for (char32_t &c : characters) {
        const QChar::UnicodeVersion version = QChar::unicodeVersion(c);
        if (version == QChar::Unicode_Unassigned || version > unicode_version) c = U' ';
        /* an accent without a letter, it would become a space */
        if (c == U'´') c = U'\'';
    }
    return QString::fromStdU32String(characters);
}

/** Leave out accents and apostrophes, and replace the letters above */
QString simpleLetters(const QString &decomposed) {
    constexpr char32_t alef = 0x0627, tatweel = 0x0640;
    std::u32string ret;
    for (const char32_t c : decomposed.toStdU32String()) {
        /* tatweel only makes an Arabic word wider */
        if (contains(accents, c) || isApostrophe(c) || c == tatweel) continue;
        /* madda and hamza, they were a part of the alef before. On other letters they stay. */
        if (c >= 0x0653 && c <= 0x0655 && ret.ends_with(alef)) continue;
        if (const std::u32string_view letters = replacement(c); !letters.empty())
            ret += letters;
        else
            ret += c;
    }
    return QString::fromStdU32String(ret);
}

QString toText(std::u32string_view characters) { return QString::fromUcs4(characters.data(), characters.size()); }

/** @param word Only letters, marks and digits, at least one of them isn't a mark */
void appendWord(QStringList &words, std::u32string_view word) {
    const auto isInPairs = [](char32_t c) { return contains(scripts_without_spaces, c); };
    while (!word.empty()) {
        const bool pairs = isInPairs(word.front());
        const auto end = std::ranges::find(word, !pairs, isInPairs);
        const std::u32string_view part = word.substr(0, end - word.begin());
        word.remove_prefix(part.size());
        if (!pairs || part.size() == 1) {
            words += toText(part);
            continue;
        }
        for (std::size_t i = 0; i + 2 <= part.size(); i++) words += toText(part.substr(i, 2));
    }
}

/** The same as below for a text with only ASCII characters, which most names are, but several times as fast */
QStringList simpleWords(QStringView text) {
    QStringList ret;
    QString word;
    for (const QChar c : text) {
        if (c == u'\'' || c == u'`') continue;
        if (c.isLetterOrNumber()) {
            word += c.toLower();
        }
        else if (!word.isEmpty()) {
            ret += word;
            word.clear();
        }
    }
    if (!word.isEmpty()) ret += word;
    return ret;
}

}  // namespace

QStringList normalised_words(QStringView text) {
    if (const QStringView used = text.first(std::min(text.size(), max_length));
        std::ranges::all_of(used, [](QChar c) { return c.unicode() < 0x80; }))
        return simpleWords(used);
    const QString decomposed = knownCharacters(text.first(std::min(text.size(), max_length)))
                                   .normalized(QString::NormalizationForm_KD)
                                   .toCaseFolded();
    const std::u32string letters = simpleLetters(decomposed).normalized(QString::NormalizationForm_C).toStdU32String();

    const auto isSeparator = [](char32_t c) { return !QChar::isLetterOrNumber(c) && !QChar::isMark(c); };
    QStringList ret;
    for (auto start = letters.begin(); start != letters.end();) {
        const auto end = std::find_if(start, letters.end(), isSeparator);
        /* marks alone are not a word */
        if (std::any_of(start, end, [](char32_t c) { return QChar::isLetterOrNumber(c); }))
            appendWord(ret, std::u32string_view(start, end));
        start = std::find_if_not(end, letters.end(), isSeparator);
    }
    return ret;
}
