#include "core/search_ranking.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <iterator>
#include <tuple>
#include <utility>

#include <QVarLengthArray>

#include "core/text_normaliser.h"

namespace {

/**
 * All numbers that decide about the order. They were set by hand with searches in Wales. tests/testSearchRanking.cpp
 * has examples of what has to stay before what.
 *
 * score = similarity (0 to 1) + importance (up to 0.34) + nearness (up to 0.3) + what is known about the reading
 */
namespace weights {
/* --- how similar a word is to one of a name, the same one has 1 */
/** `rd` and `road` */
constexpr double abbreviation = 0.97;
/** `muenchen` and `munchen`, only for a letter that can't be an umlaut: the first "ue" of `neuenbuerg` */
constexpr double unlikely_letters = 0.77;
/** The beginning of a word that is still typed: nearly nothing of it, and nearly all of it */
constexpr double beginning = 0.80;
constexpr double whole_beginning = 0.99;
/** Written in one word or in several ones */
constexpr double joined = 0.95;
/** A word with one error, less for each further one, and if already the first letter is wrong */
constexpr double one_error = 0.80;
constexpr double next_error = 0.10;
constexpr double first_letter = 0.06;
/** The same for a text that was corrected: its results have the right words, and lose this for each wrong one */
constexpr double corrected_error = 0.15;
constexpr double next_corrected_error = 0.12;
constexpr double unfinished_word = 0.05;
/** The beginning of a word with an error */
constexpr double beginning_with_error = 0.64;
/** A word is the one of a town, and not of the name, only if it fits better by this */
constexpr double town_is_better = 0.05;
constexpr double word_of_town = 0.99;

/* --- how much a word counts, compared with a long one that has 2 */
constexpr double small_word = 0.35;
constexpr double word = 1.0;
constexpr double word_per_letter = 1.0 / 8;
constexpr int longest_word = 8;

/* --- how similar a name is */
/** The part of it that doesn't depend on additional words in the name: "Cardiff" is before "Cardiff Bay" */
constexpr double without_coverage = 0.62;
/** A small word in the name that nobody typed counts like this many letters */
constexpr double small_word_in_name = 0.3;
/** The name begins with another word */
constexpr double other_beginning = 0.97;
/** All words are in another order. Few people type "castle cardiff". */
constexpr double other_order = 0.97;
/** The whole name has one error, wherever its words begin and end: "haverford wset" */
constexpr double whole_name_with_error = 0.88;

/* --- importance. For the ones that aren't here see importance(). */
constexpr double street = 0.07;
constexpr double poi = 0.05;
constexpr double known_poi = 0.10;
constexpr double useless_poi = -0.06;
constexpr double unknown_place = 0.02;

/* --- nearness: a large part has only half of its value at 8 km, a small one reaches 60 km */
constexpr double close = 0.22;
constexpr double close_distance = 8'000;
constexpr double far = 0.08;
constexpr double far_distance = 60'000;

/** A favourite or a recent place. Then one that is called like the text is before a town that is far away. */
constexpr double saved = 0.20;

/* --- the house number */
constexpr double number_found = 0.25;
constexpr double number_missing = -0.10;

/* --- the reading. A very good name with all bonuses has about 1.6, a usual one 1.2 to 1.4. */
/** "flat 2" was left out, or the end of an address. Everything that has all words is better. */
constexpr double words_left_out = -0.30;
/** The text has only a category */
constexpr double category = 1.45;
/** With "near": before all names */
constexpr double category_near = 1.60;
/** Without it: behind a place of the category with this name, before all others */
constexpr double category_and_town = 1.38;
/** The same if the town only has a similar name. Every place that is called exactly like the text is before it. */
constexpr double other_town = -1.80;
/** "caernarfon castle parking", but "castle acre swansea" is a street. So this is behind a name with all words. */
constexpr double category_and_place = 0.90;
/** Also behind such a name */
constexpr double unlikely_category = -0.45;
/** At most this with a typing error. A place with exactly the typed name has at least that much, except for car parks
 * and useless ones. */
constexpr double corrected_category = 1.03;
constexpr double name_in_category = 1.40;
constexpr double name_in_category_similarity = 0.10;
constexpr double name_in_category_nearness = 0.10;
/** The closest ones keep their order. Another place with the same name comes behind them. */
constexpr double next_in_category = -0.01;
constexpr double next_place = -0.30;
/** "shell garage" */
constexpr double brand_of_category = 0.20;
constexpr double postcode = 3.00;
constexpr double part_of_postcode = 1.40;
/** "M4": behind the road, wherever it is, and before what only has this word in its name */
constexpr double part_of_postcode_or_road = 1.05;
/** A house with this number and postcode, and the postcode itself behind it */
constexpr double house_with_postcode = 2.00;
constexpr double postcode_of_house = 1.50;
/** The text has a street, so nobody looks for the middle of the postcode */
constexpr double postcode_of_street = 1.00;
}  // namespace weights

/** More words than any real name has. Names come from the map, so they can be anything. */
constexpr qsizetype max_words_of_name = 32;
constexpr qsizetype max_words_of_row = 500;
constexpr qsizetype max_letters_of_row = 10'000;
/** `pen y fan` is `penyfan` */
constexpr std::size_t max_joined = 4;

struct Importance {
    QLatin1StringView tag;
    double value;
};
constexpr std::array importances = {
    Importance{QLatin1StringView("place=city"), 0.34},
    Importance{QLatin1StringView("place=town"), 0.27},
    Importance{QLatin1StringView("place=village"), 0.15},
    Importance{QLatin1StringView("place=suburb"), 0.15},
    Importance{QLatin1StringView("place=quarter"), 0.12},
    Importance{QLatin1StringView("place=neighbourhood"), 0.10},
    Importance{QLatin1StringView("place=county"), 0.10},
    Importance{QLatin1StringView("place=hamlet"), 0.08},
    Importance{QLatin1StringView("place=island"), 0.08},
    Importance{QLatin1StringView("aeroway=aerodrome"), weights::known_poi},
    Importance{QLatin1StringView("amenity=bus_station"), weights::known_poi},
    Importance{QLatin1StringView("amenity=hospital"), weights::known_poi},
    Importance{QLatin1StringView("amenity=theatre"), weights::known_poi},
    Importance{QLatin1StringView("amenity=university"), weights::known_poi},
    Importance{QLatin1StringView("highway=services"), weights::known_poi},
    Importance{QLatin1StringView("historic=castle"), weights::known_poi},
    Importance{QLatin1StringView("leisure=stadium"), weights::known_poi},
    Importance{QLatin1StringView("natural=beach"), weights::known_poi},
    Importance{QLatin1StringView("natural=peak"), weights::known_poi},
    Importance{QLatin1StringView("natural=water"), weights::known_poi},
    Importance{QLatin1StringView("railway=station"), weights::known_poi},
    Importance{QLatin1StringView("shop=mall"), weights::known_poi},
    Importance{QLatin1StringView("shop=supermarket"), weights::known_poi},
    Importance{QLatin1StringView("tourism=attraction"), weights::known_poi},
    Importance{QLatin1StringView("tourism=hotel"), weights::known_poi},
    Importance{QLatin1StringView("tourism=museum"), weights::known_poi},
    /* there are thousands of them, and the place that they belong to has the same name */
    Importance{QLatin1StringView("amenity=parking"), 0.0},
    Importance{QLatin1StringView("historic=archaeological_site"), weights::useless_poi},
    Importance{QLatin1StringView("railway=junction"), weights::useless_poi},
    Importance{QLatin1StringView("railway=platform"), weights::useless_poi},
    Importance{QLatin1StringView("railway=stop"), weights::useless_poi},
    Importance{QLatin1StringView("sport=climbing"), weights::useless_poi},
};

double importance(PlaceIndex::Type type, const QString &tag) {
    if (type == PlaceIndex::Type::Street) return weights::street;
    const auto found = std::ranges::find(importances, tag, &Importance::tag);
    if (found != importances.end()) return found->value;
    return type == PlaceIndex::Type::Place ? weights::unknown_place : weights::poi;
}

double nearness(const std::optional<double> &distance) {
    if (!distance) return 0;
    const double meters = std::max(0.0, std::round(*distance));
    return weights::close / (1 + meters / weights::close_distance) +
           weights::far / (1 + meters / weights::far_distance);
}

/**
 * The last digits of a calculation can differ between processors, so two results that are equally good could change
 * their places. They are cut off. The offset is a number that no sum of the weights comes close to: without it 0.97 *
 * 0.5 would be just at the limit between two values.
 */
int toScore(double value) { return static_cast<int>(std::floor(value * 10'000 + 0.3183)); }

bool isVowel(QChar c) { return QStringView(u"aeiou").contains(c); }

/**
 * Whether a letter was replaced that can't be an umlaut, because it is behind another vowel: `neuen` never means `neün`
 *
 * @param letters SearchWords::letters
 */
bool hasUnlikelyLetters(
    const QString &word, const QString &spelling, const std::vector<std::pair<QString, QString>> &letters) {
    qsizetype other = 0;
    for (qsizetype i = 0; i < word.size();) {
        const QStringView rest = QStringView(word).sliced(i);
        const QStringView other_rest = QStringView(spelling).sliced(std::min(other, spelling.size()));
        const auto found = std::ranges::find_if(letters, [&](const std::pair<QString, QString> &letter) {
            return rest.startsWith(letter.first) && !other_rest.startsWith(letter.first) &&
                   other_rest.startsWith(letter.second);
        });
        if (found == letters.end()) {
            i++;
            other++;
            continue;
        }
        if (i > 0 && isVowel(word[i - 1])) return true;
        i += found->first.size();
        other += found->second.size();
    }
    return false;
}

/** A word that is at the same time all of these */
bool isJoined(const QString &word, const QStringList &parts, qsizetype begin, std::size_t count) {
    qsizetype pos = 0;
    for (std::size_t i = 0; i < count; i++) {
        const QString &part = parts[begin + static_cast<qsizetype>(i)];
        if (!QStringView(word).sliced(pos).startsWith(part)) return false;
        pos += part.size();
    }
    return pos == word.size();
}

}  // namespace

int edit_distance(QStringView a, QStringView b, int limit, bool b_may_continue) {
    limit = std::max(limit, 0);
    const int too_far = limit + 1;
    const qsizetype size_a = a.size();
    if (b_may_continue) b = b.first(std::min(b.size(), size_a + limit));
    const qsizetype size_b = b.size();
    if (size_a - size_b > limit || size_b - size_a > limit) return too_far;

    /* rows of the usual table, but only what is close to its diagonal: the others are more than the limit anyway */
    using Row = QVarLengthArray<int, 40>;
    Row before_last(size_b + 1, too_far), last(size_b + 1, too_far), row(size_b + 1, too_far);
    for (qsizetype j = 0; j <= std::min<qsizetype>(size_b, limit); j++) last[j] = static_cast<int>(j);
    for (qsizetype i = 1; i <= size_a; i++) {
        const qsizetype begin = std::max<qsizetype>(i - limit, 0), end = std::min(i + limit, size_b);
        int best = too_far;
        for (qsizetype j = begin; j <= end; j++) {
            int value = too_far;
            if (j == 0) {
                value = static_cast<int>(i);
            }
            else {
                value = last[j - 1] + (a[i - 1] != b[j - 1]);
                if (j > begin) value = std::min(value, row[j - 1] + 1);
                if (j < i + limit) value = std::min(value, last[j] + 1);
                if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1])
                    value = std::min(value, before_last[j - 2] + 1);
            }
            row[j] = std::min(value, too_far);
            best = std::min(best, row[j]);
        }
        if (best == too_far) return too_far;
        std::swap(before_last, last);
        std::swap(last, row);
    }
    if (!b_may_continue) return last[size_b];
    return *std::min_element(last.begin() + std::max<qsizetype>(size_a - limit, 0), last.end());
}

quint32 letters_of(QStringView word) {
    quint32 ret = 0;
    for (const QChar c : word) ret |= 1u << (c.unicode() % 32);
    return ret;
}

double error_penalty(int errors, bool has_first_letter, bool is_unfinished) {
    return weights::corrected_error + weights::next_corrected_error * std::max(errors - 1, 0) +
           (has_first_letter ? 0 : weights::first_letter) + (is_unfinished ? weights::unfinished_word : 0);
}

int score_with_errors(int score, double penalty) { return score - toScore(penalty); }

int allowed_errors(QStringView word) {
    if (std::ranges::any_of(word, [](QChar c) { return c.isDigit(); })) return 0;
    return word.size() < 4 ? 0 : word.size() < 8 ? 1 : 2;
}

NameMatcher::NameMatcher(const QueryWords &query, const SearchWords &words) : m_words(words) {
    for (const QString &text : query.words) {
        Word word{.text = text, .letters = letters_of(text)};
        word.is_open = query.last_is_open && m_query.size() + 1 == static_cast<std::size_t>(query.words.size());
        word.is_small = words.small_words.contains(text);
        word.weight = word.is_small
                          ? weights::small_word
                          : weights::word + weights::word_per_letter * static_cast<double>(std::min<qsizetype>(
                                                                           text.size(), weights::longest_word));
        word.errors = allowed_errors(text);
        for (const PlaceIndex::Word &other : words.alternatives(text, word.is_open)) {
            if (other.text == text) continue;
            word.spellings.push_back(
                {other.text.split(u' ', Qt::SkipEmptyParts),
                 hasUnlikelyLetters(text, other.text, words.letters) ? weights::unlikely_letters
                                                                     : weights::abbreviation,
                 other.open});
        }
        m_joined += text;
        m_query.push_back(std::move(word));
    }
    for (std::size_t i = 0; i < m_query.size(); i++) {
        QString together = m_query[i].text;
        for (std::size_t n = i + 1; n < std::min(i + max_joined, m_query.size()); n++)
            m_query[i].joined += together += m_query[n].text;
    }
    /* if there is nothing else they are important */
    if (std::ranges::all_of(m_query, &Word::is_small)) {
        for (Word &word : m_query) word.is_small = false;
    }
}

double NameMatcher::similarity(const Word &word, const QString &other) const {
    if (word.text == other) return 1;
    double best = 0;
    const auto beginning = [&](const QString &text) {
        return weights::beginning + (weights::whole_beginning - weights::beginning) * static_cast<double>(text.size()) /
                                        static_cast<double>(other.size());
    };
    for (const Spelling &spelling : word.spellings) {
        if (spelling.words.size() != 1) continue;
        if (spelling.words.front() == other)
            best = std::max(best, spelling.similarity);
        else if (spelling.is_open && other.startsWith(spelling.words.front()))
            best = std::max(best, beginning(spelling.words.front()) * spelling.similarity);
    }
    if (word.is_open && other.startsWith(word.text)) best = std::max(best, beginning(word.text));
    if (best > 0 || word.errors == 0) return best;

    /* a wrong letter changes two bits. This leaves few words that have to be compared. */
    const quint32 letters = letters_of(other);
    if (std::popcount(word.letters & ~letters) > word.errors) return 0;
    const bool can_be_whole = std::popcount(letters & ~word.letters) <= word.errors;
    const int errors = can_be_whole ? edit_distance(word.text, other, word.errors) : word.errors + 1;
    if (errors <= word.errors)
        return weights::one_error - weights::next_error * (errors - 1) -
               (word.text.front() != other.front() ? weights::first_letter : 0);
    if (!word.is_open || other.size() <= word.text.size()) return 0;
    const int errors_of_beginning = edit_distance(word.text, other, word.errors, true);
    return errors_of_beginning <= word.errors
               ? weights::beginning_with_error - weights::next_error * (errors_of_beginning - 1)
               : 0;
}

NameMatch NameMatcher::matchName(const QStringList &name, const std::vector<double> &towns) const {
    NameMatch ret{.similarity = 0, .name = 0, .has_all_words = true, .is_all_in_name = true};
    const std::size_t size = m_query.size();
    const QString joined_name = name.join(QString());
    /* the words are at other places, or the error is in a short one */
    const auto isWholeNameWithError = [&] {
        return allowed_errors(m_joined) > 1 && edit_distance(m_joined, joined_name, 1) == 1;
    };
    constexpr NameMatch whole_name_with_error{
        .similarity = weights::whole_name_with_error, .name = 0, .has_all_words = true, .is_all_in_name = true};
    if (joined_name == m_joined) {
        const bool same_words =
            static_cast<std::size_t>(name.size()) == size && std::ranges::equal(name, m_query, {}, {}, &Word::text);
        ret.similarity = same_words ? 1 : (1 + weights::joined) / 2;
        return ret;
    }

    std::vector<int> used_by(name.size(), -1); /* the word of the query, for each one of the name */
    double sum = 0, weight = 0;
    const auto use = [&](qsizetype begin, qsizetype count, std::size_t by) {
        std::fill_n(used_by.begin() + begin, count, static_cast<int>(by));
    };
    const auto isFree = [&](qsizetype begin, qsizetype count) {
        return begin + count <= name.size() &&
               std::all_of(used_by.begin() + begin, used_by.begin() + begin + count, [](int by) { return by < 0; });
    };
    for (std::size_t i = 0; i < size; i++) {
        const Word &word = m_query[i];
        double best = 0;
        qsizetype best_begin = 0, best_count = 0;
        std::size_t joined = 1; /* how many words of the query this is for */
        const auto found = [&](double value, qsizetype begin, qsizetype count, std::size_t words = 1) {
            if (value <= best || !isFree(begin, count)) return;
            best = value;
            best_begin = begin;
            best_count = count;
            joined = words;
        };
        for (qsizetype j = 0; j < name.size(); j++) {
            found(similarity(word, name[j]), j, 1);
            for (const Spelling &spelling : word.spellings) {
                const qsizetype count = spelling.words.size();
                if (count > 1 && j + count <= name.size() &&
                    std::equal(spelling.words.begin(), spelling.words.end(), name.begin() + j))
                    found(spelling.similarity, j, count);
            }
        }
        if (best < weights::joined) {
            for (qsizetype j = 0; j < name.size(); j++) {
                for (qsizetype n = 0; n < word.joined.size(); n++) {
                    if (word.joined[n] == name[j]) found(weights::joined, j, 1, static_cast<std::size_t>(n) + 2);
                }
                for (std::size_t count = 2; count <= max_joined && j + static_cast<qsizetype>(count) <= name.size();
                     count++) {
                    if (isJoined(word.text, name, j, count)) found(weights::joined, j, static_cast<qsizetype>(count));
                }
            }
        }
        const bool is_of_town = best < weights::joined && towns[i] > best + weights::town_is_better;
        if (is_of_town) {
            best = towns[i] * weights::word_of_town;
            joined = 1;
        }
        if (best > 0 && !is_of_town) use(best_begin, best_count, i);
        for (std::size_t n = i; n < i + joined; n++) {
            sum += m_query[n].weight * best;
            weight += m_query[n].weight;
            if (m_query[n].is_small) continue;
            ret.has_all_words &= best > 0;
            ret.is_all_in_name &= best > 0 && !is_of_town;
        }
        i += joined - 1;
    }

    double covered = 0, all = 0;
    int swapped = 0, steps = 0, last = -1;
    for (qsizetype j = 0; j < name.size(); j++) {
        const double letters =
            m_words.small_words.contains(name[j]) ? weights::small_word_in_name : static_cast<double>(name[j].size());
        all += letters;
        if (used_by[j] < 0) continue;
        covered += letters;
        if (last >= 0) {
            steps++;
            swapped += used_by[j] < last;
        }
        last = used_by[j];
    }
    /* "bridge end" and "Bridgend" */
    if (last < 0) return isWholeNameWithError() ? whole_name_with_error : NameMatch();
    ret.similarity = sum / weight * (weights::without_coverage + (1 - weights::without_coverage) * covered / all);
    if (used_by.front() < 0) ret.similarity *= weights::other_beginning;
    if (steps > 0) ret.similarity *= 1 - (1 - weights::other_order) * swapped / steps;
    if (ret.similarity < weights::whole_name_with_error && isWholeNameWithError()) return whole_name_with_error;
    return ret;
}

NameMatch NameMatcher::match(const QStringList &names, const QStringList &context) const {
    NameMatch best;
    if (m_query.empty()) return best;
    qsizetype words_left = max_words_of_row, letters_left = max_letters_of_row;
    const auto normalised = [&](const QString &text) {
        /* a name without words still costs time */
        words_left--;
        letters_left -= text.size();
        QStringList ret = normalised_words(text);
        ret.resize(std::min({ret.size(), max_words_of_name, std::max<qsizetype>(words_left, 0)}));
        words_left -= ret.size();
        return ret;
    };
    std::vector<double> towns(m_query.size(), 0);
    for (qsizetype i = 0; i < context.size() && words_left > 0 && letters_left > 0; i++) {
        for (const QString &word : normalised(context[i])) {
            for (std::size_t n = 0; n < towns.size(); n++) towns[n] = std::max(towns[n], similarity(m_query[n], word));
        }
    }
    words_left = max_words_of_row;
    letters_left = max_letters_of_row;
    for (qsizetype i = 0; i < names.size() && words_left > 0 && letters_left > 0; i++) {
        const QStringList name = normalised(names[i]);
        if (name.isEmpty()) continue;
        NameMatch match = matchName(name, towns);
        if (match.similarity <= best.similarity) continue;
        match.name = static_cast<int>(i);
        best = match;
    }
    return best;
}

int score_of(const QueryReading &reading, const NamedResult &result) {
    const double near = nearness(result.distance);
    double score = result.match.similarity + importance(result.type, result.tag) + near;
    if (result.is_saved) score += weights::saved;
    if (result.number == NamedResult::Number::Found) score += weights::number_found;
    if (result.number == NamedResult::Number::Missing) score += weights::number_missing;
    if (reading.kind == QueryReading::Kind::Category) score += weights::brand_of_category;
    if (result.is_of_category && result.match.is_all_in_name)
        score = std::max(
            score, weights::name_in_category + weights::name_in_category_similarity * result.match.similarity +
                       weights::name_in_category_nearness * near);
    if (reading.leaves_words_out) score += weights::words_left_out;
    return toScore(score);
}

bool is_well_known(PlaceIndex::Type type, const QString &tag) { return importance(type, tag) >= weights::known_poi; }

int score_in_category(const QueryReading &reading, int position, const PlaceOfReading &around) {
    double score = weights::category;
    if (reading.place_is_sure && (reading.postcode || !reading.place.isEmpty()))
        score = weights::category_near;
    else if (!reading.place.isEmpty())
        score = around.is_town
                    ? weights::category_and_town + weights::other_town * (1 - std::clamp(around.similarity, 0.0, 1.0))
                    : weights::category_and_place;
    if (reading.is_unlikely) score += weights::unlikely_category;
    if (reading.is_corrected) score = std::min(score, weights::corrected_category);
    score += around.number * weights::next_place + position * weights::next_in_category;
    if (reading.leaves_words_out) score += weights::words_left_out;
    return toScore(score);
}

int score_of_postcode(const QueryReading &reading) {
    if (!reading.postcode) return 0;
    const bool is_part = reading.postcode->code.size() < reading.postcode->length;
    if (reading.kind == QueryReading::Kind::Address) return toScore(weights::house_with_postcode);
    if (reading.name.isEmpty())
        return toScore(
            !is_part              ? weights::postcode
            : reading.is_unlikely ? weights::part_of_postcode_or_road
                                  : weights::part_of_postcode);
    const bool is_number = reading.name.words.size() == 1 && reading.name.words.front().front().isDigit();
    return toScore(is_number ? weights::postcode_of_house : weights::postcode_of_street);
}

bool comes_before(const Rank &a, const Rank &b) {
    if (a.score != b.score) return a.score > b.score;
    /* what a computer calculates for the same distance can differ in the last digits */
    const auto key = [](const Rank &rank) {
        const auto rounded = [](double value) { return static_cast<qint64>(std::floor(value + 0.3183)); };
        return std::tuple(
            rounded(rank.distance), QStringView(rank.name), rounded(rank.position.lat * 1e6),
            rounded(rank.position.lng * 1e6), rank.id);
    };
    return key(a) < key(b);
}
