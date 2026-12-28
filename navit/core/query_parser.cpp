#include "core/query_parser.h"

#include <algorithm>
#include <functional>
#include <utility>

#include "core/coordinate_text.h"
#include "core/search_ranking.h"
#include "core/text_normaliser.h"

namespace {

/* Longer texts aren't from somebody who searches for a place */
constexpr qsizetype max_length = 1'000;
constexpr qsizetype max_words = 32;
/** The longest phrase in the word files has 5 words */
constexpr qsizetype max_phrase = 5;
/** Shorter ones are the beginning of too many categories */
constexpr qsizetype min_category_beginning = 3;
/** An error in a shorter one makes another word: "burger" isn't "Burgen", the German castles */
constexpr qsizetype min_phrase_with_error = 6, min_word_with_error = 8;
/** "Flat 2, 14 Mill Lane, Cardiff 5" */
constexpr std::size_t max_house_numbers = 3;

struct Token {
    QString word;
    QChar joined_with;       /**< A hyphen or slash between this word and the next one */
    bool starts_part = true; /**< It is behind a comma or a new line */
    bool ends_part = true;
    bool is_last = false; /**< The last one of the text, and there is nothing behind it: it may go on */
};
using Tokens = std::vector<Token>;

/** @return The words of the text with what was between them */
Tokens tokensOf(QStringView text) {
    const auto isJoint = [](QChar c) { return c == u'-' || c == u'/' || c == QChar(0x2013); };
    Tokens ret;
    bool starts_part = true;
    for (qsizetype start = 0; start < text.size() && std::cmp_less_equal(ret.size(), max_words);) {
        const auto end =
            std::find_if(text.begin() + start, text.end(), [&](QChar c) { return is_between_lines(c) || isJoint(c); });
        const QStringView part = text.sliced(start, end - text.begin() - start);
        for (const QString &word : normalised_words(part)) {
            ret.push_back({.word = word, .joined_with = {}, .starts_part = starts_part, .ends_part = false});
            starts_part = false;
        }
        start += part.size() + 1;
        if (end == text.end() || ret.empty()) continue;
        if (is_between_lines(*end)) {
            ret.back().ends_part = true;
            starts_part = true;
        }
        else if (!part.isEmpty()) {
            ret.back().joined_with = *end == u'/' ? u'/' : u'-';
        }
    }
    if (ret.empty()) return ret;
    ret.back().ends_part = true;
    const QChar last = text.back();
    ret.back().is_last = last.isLetterOrNumber() || last.isMark() || last.isSurrogate();
    if (std::cmp_greater(ret.size(), max_words)) ret.resize(max_words);
    return ret;
}

QString join(const Tokens &tokens, qsizetype begin, qsizetype count) {
    QString ret;
    for (qsizetype i = begin; i < begin + count; i++) {
        if (i > begin) ret += u' ';
        ret += tokens[i].word;
    }
    return ret;
}

Tokens without(const Tokens &tokens, qsizetype begin, qsizetype count) {
    Tokens ret = tokens;
    ret.erase(ret.begin() + begin, ret.begin() + begin + count);
    return ret;
}

Tokens part(const Tokens &tokens, qsizetype begin, qsizetype count) {
    return Tokens(tokens.begin() + begin, tokens.begin() + begin + count);
}

QueryWords wordsOf(const Tokens &tokens) {
    QueryWords ret;
    for (const Token &token : tokens) ret.words += token.word;
    ret.last_is_open = !tokens.empty() && tokens.back().is_last;
    return ret;
}

struct Range {
    qsizetype begin = 0;
    qsizetype count = 0; /**< 0 if there is none */
    explicit operator bool() const { return count > 0; }
};

/** The longest phrase that begins with a word */
Range phraseAt(const Tokens &tokens, qsizetype begin, const QSet<QString> &phrases) {
    const qsizetype size = std::ssize(tokens);
    for (qsizetype count = std::min(max_phrase, size - begin); count > 0; count--) {
        if (phrases.contains(join(tokens, begin, count))) return {begin, count};
    }
    return {};
}

/** The longest phrase that ends before a word */
Range phraseBefore(const Tokens &tokens, qsizetype end, const QSet<QString> &phrases) {
    for (qsizetype count = std::min(max_phrase, end); count > 0; count--) {
        if (phrases.contains(join(tokens, end - count, count))) return {end - count, count};
    }
    return {};
}

bool isNumber(const QString &word) {
    const auto digits = std::ranges::find_if_not(word, [](QChar c) { return c.isDigit(); }) - word.begin();
    return digits > 0 && digits <= 5 &&
           (digits == word.size() || (digits + 1 == word.size() && word.back().isLetter()));
}
bool isPlainNumber(const QString &word) { return isNumber(word) && !word.back().isLetter(); }
bool isLetter(const QString &word) { return word.size() == 1 && word.front().isLetter(); }

/** @brief Finds the readings of one text */
class Parser {
   public:
    Parser(Tokens tokens, const SearchWords &words) : m_words(words), m_all(std::move(tokens)) {}

    std::vector<QueryReading> readings() {
        Tokens tokens = m_all;
        QueryReading common;
        removeUnits(tokens);
        removeOpen(tokens, common);
        common.leaves_words_out = tokens.size() != m_all.size() && !common.open_now && !common.always_open;

        bool has_postcode = false;
        for (const PostcodePattern &pattern : m_words.postcodes) has_postcode |= addPostcode(tokens, common, pattern);
        if (!has_postcode) {
            const std::vector<PartOfPostcode> parts = partsOfPostcode(tokens, common);
            for (const PartOfPostcode &part : parts) {
                if (!part.reading.is_unlikely) addFromPostcode(part);
            }
            addText(tokens, common);
            for (const PartOfPostcode &part : parts) {
                if (part.rest.empty())
                    addFromPostcode(part);
                else
                    addText(part.rest, part.reading);
            }
        }
        /* "24/7 leith walk" can also be a door in the house 24 */
        if (!m_with_numbers.empty()) addAddresses(m_with_numbers, {});
        /* this always finds something if a name was taken for something else */
        add({.kind = Kind::Name, .name = wordsOf(m_all)});
        if (!has_postcode) addFirstPart(tokens, common);
        for (const auto &[rest, reading] : std::as_const(m_beside_postcode)) addFirstPart(rest, reading);
        return std::move(m_readings);
    }

   private:
    using Kind = QueryReading::Kind;
    struct CategoryPhrase {
        Range range;
        QStringList ids;
        bool is_complete = true; /**< Otherwise it is only probable */
        bool is_corrected = false;
    };
    struct PartOfPostcode {
        Tokens rest; /**< The other words */
        QueryReading reading;
    };

    const SearchWords &m_words;
    const Tokens m_all;
    std::vector<QueryReading> m_readings;
    /** The text without its postcode */
    std::vector<std::pair<Tokens, QueryReading>> m_beside_postcode;
    /** The text with the numbers that were taken for "24/7", if that isn't sure */
    Tokens m_with_numbers;

    void add(QueryReading reading) {
        /* what tells them apart is the same, except for what was left out */
        const auto same = std::ranges::find_if(m_readings, [&](const QueryReading &other) {
            QueryReading copy = other;
            copy.leaves_words_out = reading.leaves_words_out;
            copy.is_first_line = reading.is_first_line;
            return copy == reading;
        });
        if (same == m_readings.end()) m_readings.push_back(std::move(reading));
    }

    bool isSmall(const Token &token) const { return m_words.small_words.contains(token.word); }

    /** Words like "in" and "at" are also in many names */
    bool isSureNear(const Tokens &tokens, const Range &near) const {
        return near && (near.count > 1 || !isSmall(tokens[near.begin]));
    }
    bool isCategory(const Tokens &tokens, qsizetype begin, qsizetype count) const {
        return m_words.category_phrases.contains(join(tokens, begin, count));
    }

    /** "flat 2, 14 High Street": what is in the house isn't in the map */
    void removeUnits(Tokens &tokens) const {
        for (qsizetype i = 0; i + 1 < std::ssize(tokens); i++) {
            const Range unit = phraseAt(tokens, i, m_words.units);
            if (!unit) continue;
            const qsizetype number = unit.begin + unit.count;
            if (number >= std::ssize(tokens)) return;
            const bool has_number = isNumber(tokens[number].word) || isLetter(tokens[number].word);
            /* something has to be left */
            if (!has_number || unit.count + 1 == std::ssize(tokens)) continue;
            qsizetype count = unit.count + 1;
            /* "flat 2/1": the first one on the second floor */
            while (tokens[unit.begin + count - 1].joined_with == u'/' && unit.begin + count < std::ssize(tokens) &&
                   isNumber(tokens[unit.begin + count].word) && count + 1 < std::ssize(tokens))
                count++;
            tokens = without(tokens, unit.begin, count);
            return;
        }
    }

    /** "supermarket open now". A single word like "open" can be a part of a name, so there has to be a category. */
    void removeOpen(Tokens &tokens, QueryReading &common) {
        for (const auto &[phrases, flag] :
             {std::pair(&m_words.always_open, &QueryReading::always_open),
              std::pair(&m_words.open_now, &QueryReading::open_now)}) {
            for (qsizetype i = 0; i < std::ssize(tokens); i++) {
                const Range phrase = phraseAt(tokens, i, *phrases);
                if (!phrase || phrase.count == std::ssize(tokens)) continue;
                const Tokens rest = without(tokens, phrase.begin, phrase.count);
                if (phrase.count == 1) {
                    const bool is_at_end = i == 0 || i + 1 == std::ssize(tokens);
                    /* "restaurants open near me", "pubs open in cardiff" */
                    const bool is_before_near =
                        !is_at_end && isCategory(tokens, 0, i) &&
                        (phraseAt(tokens, i + 1, m_words.near_me) || phraseAt(tokens, i + 1, m_words.near));
                    if (!is_before_near && (!is_at_end || categoryPhrases(rest).empty())) continue;
                }
                /* "24/7" is also the number of a house, and in "24, 7 high street" nothing else */
                if (std::all_of(tokens.begin() + i, tokens.begin() + i + phrase.count, [](const Token &token) {
                        return isPlainNumber(token.word);
                    })) {
                    if (std::any_of(tokens.begin() + i, tokens.begin() + i + phrase.count - 1, [](const Token &token) {
                            return token.ends_part;
                        }))
                        continue;
                    const std::vector<QueryReading> categories = categoryReadings(rest, {}, false).first;
                    const auto isStreet = [&](const Token &token) { return m_words.streets.contains(token.word); };
                    if (categories.empty() && std::ranges::any_of(rest, isStreet)) continue;
                    if (std::ranges::none_of(categories, &QueryReading::place_is_sure)) m_with_numbers = tokens;
                }
                tokens = rest;
                common.*flag = true;
                break;
            }
        }
    }

    /** @return Whether there is one in the text */
    bool addPostcode(const Tokens &tokens, const QueryReading &common, const PostcodePattern &pattern) {
        const QString text = join(tokens, 0, std::ssize(tokens));
        const QRegularExpressionMatch match = pattern.whole.match(text);
        if (!match.hasMatch() || match.capturedLength() == 0) return false;
        const QString code = (match.captured(1) + match.captured(2)).toUpper();
        const qsizetype begin = QStringView(text).first(match.capturedStart()).count(u' ');
        const qsizetype count = match.capturedView().count(u' ') + 1;

        QueryReading reading = common;
        reading.postcode = {.code = code, .length = static_cast<int>(code.size())};
        const Tokens rest = besidePostcode(tokens, begin, count);
        if (!rest.empty()) {
            m_beside_postcode.emplace_back(rest, reading);
            addText(rest, reading);
        }
        reading.kind = Kind::Postcode;
        reading.name = wordsOf(rest);
        add(reading);
        /* in some countries it is only a number, which the house can have as well */
        if (std::ranges::all_of(code, [](QChar c) { return c.isDigit(); })) addAddresses(tokens, common);
        return true;
    }

    /** @return The words that aren't in the postcode, and not the "near" in front of it */
    Tokens besidePostcode(const Tokens &tokens, qsizetype begin, qsizetype count) const {
        Tokens ret = part(tokens, 0, begin);
        while (!ret.empty()) {
            const Range near = phraseBefore(ret, std::ssize(ret), m_words.near);
            /* the "a" of "12 a cf10 1ep" is a part of the number */
            const bool can_leave_out = isSmall(ret.back()) && (ret.size() == 1 || !isNumber(ret[ret.size() - 2].word));
            if (!near && !can_leave_out) break;
            ret.resize(ret.size() - static_cast<std::size_t>(near ? near.count : 1));
        }
        /* what is on both sides of it doesn't belong together */
        if (!ret.empty()) ret.back().ends_part = true;
        const std::size_t before = ret.size();
        ret.insert(ret.end(), tokens.begin() + begin + count, tokens.end());
        if (before < ret.size()) ret[before].starts_part = true;
        return ret;
    }

    /** "CF10 1", or "high street cf10". One that can be the number of a road is unlikely: "M4" is a motorway for most
     * people. */
    std::vector<PartOfPostcode> partsOfPostcode(const Tokens &tokens, const QueryReading &common) const {
        std::vector<PartOfPostcode> ret;
        for (const PostcodePattern &pattern : m_words.postcodes) {
            const auto addPart = [&](qsizetype begin, qsizetype count) {
                const QRegularExpressionMatch match = pattern.part.match(join(tokens, begin, count));
                if (!match.hasMatch()) return false;
                QueryReading reading = common;
                reading.postcode = {
                    .code = (match.captured(1) + match.captured(2)).toUpper(),
                    .length = static_cast<int>(match.capturedLength(1)) + pattern.rest};
                const QStringView code = reading.postcode->code;
                reading.is_unlikely = count == 1 && code.front().isLetter() &&
                                      std::ranges::all_of(code.sliced(1), [](QChar c) { return c.isDigit(); });
                ret.push_back({besidePostcode(tokens, begin, count), reading});
                return true;
            };
            const qsizetype size = std::ssize(tokens);
            if (size == 0 || addPart(0, size) || size == 1) continue;
            /* a number alone is the one of a house */
            const auto hasLetter = [&](qsizetype i) { return !isNumber(tokens[i].word); };
            if (hasLetter(size - 1) && addPart(size - 1, 1)) continue;
            if (hasLetter(0)) addPart(0, 1);
        }
        return ret;
    }

    /** What has the postcode for certain: "cf10", "parking near cf10" */
    void addFromPostcode(const PartOfPostcode &part) {
        if (part.rest.empty()) {
            QueryReading reading = part.reading;
            reading.kind = Kind::Postcode;
            add(reading);
            return;
        }
        for (const QueryReading &reading : categoryReadings(part.rest, part.reading, false).first) {
            if (reading.place_is_sure && !reading.is_corrected) add(reading);
        }
    }

    /** "12 High Street, Newtown, Cardiff, Wales, UK": people copy more than the index knows, for example the country */
    void addFirstPart(const Tokens &tokens, QueryReading reading) {
        const auto name = std::ranges::find_if_not(tokens, isNumber, &Token::word);
        const auto end = std::find_if(name, tokens.end(), [](const Token &token) { return token.ends_part; });
        if (end == tokens.end() || end + 1 == tokens.end()) return;
        const Tokens first(tokens.begin(), end + 1);
        reading.leaves_words_out = true;
        reading.is_first_line = true;
        addAddresses(first, reading);
        reading.kind = Kind::Name;
        reading.name = wordsOf(first);
        add(reading);
    }

    /** @brief Remove "near me" and the like, around here is always better
     * @return Whether it was there */
    bool removeNearMe(Tokens &tokens) const {
        /* "nearest petrol station", "the nearest petrol station" */
        for (qsizetype i = 0; i < std::ssize(tokens); i++) {
            const Range first = phraseAt(tokens, i, m_words.near_me);
            if (first && first.begin + first.count < std::ssize(tokens)) {
                tokens = without(tokens, 0, first.begin + first.count);
                return true;
            }
            if (first || !isSmall(tokens[i])) break;
        }
        const Range last = phraseBefore(tokens, std::ssize(tokens), m_words.near_me);
        Tokens rest = part(tokens, 0, last.begin);
        if (!last || std::ranges::all_of(rest, [this](const Token &token) { return isSmall(token); })) return false;
        tokens = std::move(rest);
        while (tokens.size() > 1 && isSmall(tokens.back()) && !isNumber(tokens[tokens.size() - 2].word))
            tokens.pop_back();
        return true;
    }

    /** @param common With a postcode if there was one beside these words. If that is unlikely, only the categories
     * around it are: for the other readings the map tells whether it is right. */
    void addText(Tokens tokens, QueryReading common) {
        const bool near_me = removeNearMe(tokens);
        /* "near tenby" is the town */
        if (const Range near = phraseAt(tokens, 0, m_words.near);
            near && near.count < std::ssize(tokens) && !isSmall(tokens.front()) &&
            !m_words.near_me.contains(join(tokens, 0, std::ssize(tokens))))
            tokens = without(tokens, 0, near.count);

        auto [likely, unlikely] = categoryReadings(tokens, common, near_me);
        common.is_unlikely = false;
        const bool is_sure = std::ranges::any_of(
            likely, [](const QueryReading &reading) { return reading.place_is_sure && !reading.is_corrected; });
        /* "parking near cardiff castle" isn't about castles */
        if (is_sure) std::erase_if(likely, std::not_fn(&QueryReading::place_is_sure));
        if (is_sure) std::ranges::for_each(likely, [this](const QueryReading &reading) { add(reading); });
        addAddresses(tokens, common);
        if (!is_sure) {
            std::ranges::for_each(likely, [this](const QueryReading &reading) { add(reading); });
            if (!common.postcode) addNameNearPlace(tokens, common);
        }
        if (!common.postcode || !std::ranges::all_of(tokens, isPlainNumber, &Token::word)) {
            QueryReading name = common;
            name.kind = Kind::Name;
            name.name = wordsOf(tokens);
            add(name);
        }
        std::ranges::for_each(unlikely, [this](const QueryReading &reading) { add(reading); });
    }

    /** "tesco near swansea". Words like "in" and "at" are in many names, and can be left out anyway. */
    void addNameNearPlace(const Tokens &tokens, const QueryReading &common) {
        for (qsizetype i = 1; i + 1 < std::ssize(tokens); i++) {
            const Range near = phraseAt(tokens, i, m_words.near);
            const qsizetype end = near.begin + near.count;
            if (!isSureNear(tokens, near) || end == std::ssize(tokens) || isPlainNumber(tokens[end].word)) continue;
            QueryReading reading = common;
            reading.kind = Kind::Name;
            reading.name = wordsOf(part(tokens, 0, i));
            reading.place = wordsOf(part(tokens, end, std::ssize(tokens) - end));
            reading.place_is_sure = true;
            add(reading);
            return;
        }
    }

    struct HouseNumber {
        Range range;
        QString text;
        bool may_be_shorter = false; /**< The letter behind the number can be the next word */
    };
    /** The number that begins with a word: `12`, `12a`, `12 a`, `12-14`, or the 5 of `5/3/12` */
    HouseNumber houseNumberAt(const Tokens &tokens, qsizetype begin) const {
        const qsizetype size = std::ssize(tokens);
        if (!isNumber(tokens[begin].word)) return {};
        HouseNumber ret{{begin, 1}, tokens[begin].word};
        const QChar joined_with = tokens[begin].joined_with;
        if (begin + 1 == size || tokens[begin].ends_part) return ret;
        const QString &next = tokens[begin + 1].word;
        if (joined_with == u'-' && isNumber(next)) return {{begin, 2}, ret.text + u'-' + next};
        /* "12 a", but not "12 n main street". It can also be a word, like in "22 y sgwar". */
        if (isPlainNumber(ret.text) && isLetter(next) && next.front().unicode() < 0x80 &&
            (tokens[begin + 1].ends_part || !m_words.abbreviations.contains(next)))
            return {{begin, 2}, ret.text + next, !tokens[begin + 1].ends_part && isSmall(tokens[begin + 1])};
        /* stairs and doors aren't in the map */
        qsizetype end = begin;
        while (tokens[end].joined_with == u'/' && end + 1 < size && isNumber(tokens[end + 1].word)) end++;
        ret.range.count = end + 1 - begin;
        return ret;
    }

    /** The number can be before the street or behind it, everywhere. The more likely places are tried first. */
    void addAddresses(const Tokens &tokens, const QueryReading &common) {
        std::vector<std::pair<int, HouseNumber>> numbers;
        for (qsizetype i = 0; i < std::ssize(tokens); i++) {
            const HouseNumber number = houseNumberAt(tokens, i);
            if (!number.range) continue;
            const qsizetype end = i + number.range.count;
            const int place = i == 0                      ? 0
                              : end == std::ssize(tokens) ? 1
                              : tokens[i].starts_part     ? 2
                              : tokens[end - 1].ends_part ? 3
                                                          : 4;
            numbers.emplace_back(place, number);
            if (number.may_be_shorter) numbers.emplace_back(place, HouseNumber{{i, 1}, tokens[i].word});
            i = end - 1;
        }
        std::ranges::stable_sort(numbers, {}, &std::pair<int, HouseNumber>::first);
        if (numbers.size() > max_house_numbers) numbers.resize(max_house_numbers);
        for (const auto &[place, number] : numbers) {
            QueryReading reading = common;
            reading.kind = Kind::Address;
            reading.house_number = normalised_house_number(number.text);
            reading.name = wordsOf(without(tokens, number.range.begin, number.range.count));
            if (reading.name.isEmpty() && !reading.postcode) continue;
            add(reading);
        }
    }

    /** @return Whether the words from `begin` on are a place: "near the train station". There is something before it.
     */
    bool isBehindNear(const Tokens &tokens, qsizetype begin) const {
        for (qsizetype end = begin; end > 0; end--) {
            if (const Range near = phraseBefore(tokens, end, m_words.near)) return near.begin > 0;
            if (!isSmall(tokens[end - 1])) break;
        }
        return false;
    }

    /** @return The longest phrases at the beginning and at the end. Several ones if they have the same length. */
    std::vector<CategoryPhrase> categoryPhrases(const Tokens &tokens) const {
        std::vector<CategoryPhrase> ret;
        const qsizetype size = std::ssize(tokens);
        const auto find = [&](qsizetype begin, qsizetype count) {
            const auto found = m_words.category_phrases.find(join(tokens, begin, count));
            if (found != m_words.category_phrases.end()) ret.push_back({{begin, count}, found->second});
            return found != m_words.category_phrases.end();
        };
        /* "parking near train station": what is searched for is before the "near", even if the place is a longer
         * phrase */
        for (qsizetype count = std::min(max_phrase, size - 2); count > 0; count--) {
            const Range near = phraseAt(tokens, count, m_words.near);
            if (near && near.begin + near.count < size && find(0, count)) return ret;
        }
        /* "tesco near tenby train station" */
        bool end_is_place = false;
        for (qsizetype i = 1; i + 1 < size && !end_is_place; i++)
            end_is_place = isSureNear(tokens, phraseAt(tokens, i, m_words.near));

        for (qsizetype count = std::min(max_phrase, size); count > 0 && ret.empty(); count--) {
            find(0, count);
            if (count < size && !end_is_place && isCategory(tokens, size - count, count)) {
                /* "hilton at bus station" isn't about "station" either */
                end_is_place = isBehindNear(tokens, size - count);
                if (!end_is_place) find(size - count, count);
                continue;
            }
            if (count > 1 && ret.empty()) addUnfinished(tokens, count, end_is_place, ret);
            if (count > 1 && ret.empty()) addWithError(tokens, count, end_is_place, ret);
        }
        /* a single word like this is more often something else */
        if (ret.empty() && size > 0) addUnfinished(tokens, 1, end_is_place, ret);
        if (ret.empty() && size > 0) addWithError(tokens, 1, end_is_place, ret);
        return ret;
    }

    /** "petrol staton" */
    void addWithError(
        const Tokens &tokens, qsizetype count, bool end_is_place, std::vector<CategoryPhrase> &phrases) const {
        const qsizetype end = std::ssize(tokens) - count;
        const qsizetype min_size = count > 1 ? min_phrase_with_error : min_word_with_error;
        for (const qsizetype begin : {qsizetype(0), end}) {
            if (begin > 0 && (end_is_place || isBehindNear(tokens, begin))) continue;
            const QString text = join(tokens, begin, count);
            if (text.size() < min_size || !phrases.empty()) continue;
            /* few people get the first letter wrong, and this leaves few phrases to compare */
            for (auto i = m_words.category_phrases.lower_bound(text.first(1));
                 i != m_words.category_phrases.end() && i->first.startsWith(text.front()); ++i) {
                if (i->first.size() < min_size || edit_distance(text, i->first, 1) > 1) continue;
                phrases.push_back({{begin, count}, i->second, false, true});
                break;
            }
        }
    }

    /** "tenby petrol sta" */
    void addUnfinished(
        const Tokens &tokens, qsizetype count, bool end_is_place, std::vector<CategoryPhrase> &phrases) const {
        const qsizetype begin = std::ssize(tokens) - count;
        if (begin > 0 && (end_is_place || isBehindNear(tokens, begin))) return;
        const QString text = join(tokens, begin, count);
        if (!tokens.back().is_last || text.size() < min_category_beginning) return;
        const QStringList *best = nullptr;
        const auto rank = [&](const QStringList &ids) { return m_words.category(ids.first()); };
        for (auto i = m_words.category_phrases.lower_bound(text);
             i != m_words.category_phrases.end() && i->first.startsWith(text); ++i) {
            /* they are in the order of their use */
            if (!best || rank(i->second) < rank(*best)) best = &i->second;
        }
        if (best) phrases.push_back({{begin, count}, *best, false});
    }

    /** @return The ones that are more likely than a name with these words, and the others */
    std::pair<std::vector<QueryReading>, std::vector<QueryReading>> categoryReadings(
        const Tokens &tokens, const QueryReading &common, bool near_me) const {
        std::pair<std::vector<QueryReading>, std::vector<QueryReading>> ret;
        const qsizetype size = std::ssize(tokens);
        for (const CategoryPhrase &phrase : categoryPhrases(tokens)) {
            const bool is_first = phrase.range.begin == 0;
            Tokens rest = without(tokens, phrase.range.begin, phrase.range.count);
            QueryReading reading = common;
            reading.kind = Kind::Category;
            reading.categories = phrase.ids;
            reading.is_corrected = phrase.is_corrected;

            bool is_likely = phrase.is_complete || phrase.range.count > 1 || common.open_now || common.always_open;
            /* a station road isn't a station */
            if (is_first && !rest.empty() && m_words.streets.contains(rest.front().word)) is_likely = false;
            /* "ffordd y castell" */
            const auto isPartOfStreet = [&](const Token &token) {
                return isSmall(token) || m_words.streets.contains(token.word);
            };
            if (std::ranges::all_of(rest, isPartOfStreet) && !rest.empty()) {
                is_likely = false;
                rest.clear();
            }

            if (is_first && !rest.empty()) {
                const Range near = phraseAt(rest, 0, m_words.near);
                if (near && near.count < std::ssize(rest)) {
                    /* "Hotel am Markt" is a name */
                    reading.place_is_sure = isSureNear(rest, near);
                    rest = without(rest, near.begin, near.count);
                }
            }
            reading.place = wordsOf(rest);
            reading.place_is_sure |= rest.empty() && (near_me || (phrase.is_complete && size == phrase.range.count));
            if (reading.place_is_sure) is_likely = true;
            reading.is_unlikely |= !is_likely;
            (is_likely ? ret.first : ret.second).push_back(std::move(reading));
        }
        return ret;
    }
};

}  // namespace

bool is_between_lines(QChar c) {
    return c == u',' || c == u';' || c == u'\n' || c == QChar(0x060C) /* Arabic */ || c == QChar(0x3001) ||
           c == QChar(0xFF0C) /* Chinese and Japanese */;
}

QString normalised_house_number(const QString &text) {
    QString ret;
    bool has_space = false;
    for (const QChar c : text.toLower()) {
        if (c.isSpace()) {
            has_space = true;
            continue;
        }
        /* "92 90" are two houses, and not number 9290 */
        if (has_space && !ret.isEmpty() && ret.back().isDigit() && c.isDigit()) ret += u';';
        ret += c.isDigit() ? QChar(static_cast<char16_t>(u'0' + c.digitValue())) : c;
        has_space = false;
    }
    return ret;
}

std::vector<QueryReading> parse_query(QStringView text, const SearchWords &words) {
    /* not if German is only the language of a map: for a French user it is the west */
    const bool o_is_east = words.first_language == QLatin1StringView("de");
    using Kind = QueryReading::Kind;
    std::optional<GeoCoord> view;
    const std::optional<LinkedPlace> link = read_map_link(text);
    if (link) {
        if (link->position && !link->is_view)
            return {
                {.kind = Kind::Coordinates,
                 .position = link->position,
                 .position_name = link->name,
                 .from_route = link->is_route}};
        text = link->text;
        view = link->position;
    }
    if (const std::optional<GeoCoord> position = read_coordinates(text, o_is_east))
        return {{.kind = Kind::Coordinates, .position = position}};

    const Tokens tokens = tokensOf(text.first(std::min(text.size(), max_length)));
    std::vector<QueryReading> ret;
    if (!tokens.empty()) ret = Parser(tokens, words).readings();
    if (view) ret.push_back({.kind = Kind::Coordinates, .position = view});
    for (QueryReading &reading : ret) reading.from_route = link && link->is_route;
    return ret;
}
