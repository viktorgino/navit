#include "core/spelling.h"

#include <algorithm>
#include <span>
#include <tuple>
#include <utility>

#include "core/search_ranking.h"
#include "core/text_normaliser.h"

namespace {

/** A word that fewer rows have can be an error in the map */
constexpr int min_rows_of_known_word = 5;
/** For a word that only the map has like this, another one has to be that much more frequent */
constexpr int min_rows_factor = 10;
/** Similar words in a question, for one of the user. The others have more errors or are rarer. */
constexpr std::size_t max_similar = 12;
constexpr std::size_t max_similar_part = 3;
/** The shorter ones are the beginning of too much. If somebody types the texts of tests/data/search letter by letter,
 * the right result is there after the most letters with 4, but with 5 it doesn't disappear again as often. See
 * navit_search_quality --every-letter. */
constexpr qsizetype min_unfinished_word = 5;
/** For words that belong together or apart, and have an error as well */
constexpr qsizetype min_part = 2, min_first_part = 4, max_split = 16;
/** Two words that are at least that long can also be a name and its town: "tescocardiff" */
constexpr qsizetype min_long_part = 4;
/** Beside another part with an error. With shorter ones nearly each word is two others: "debrecen" isn't "de brecon".
 */
constexpr qsizetype min_right_part = 3;
/** Only the space is missing */
constexpr double apart_penalty = 0.05;
/** An error in the map is only assumed for a long word */
constexpr qsizetype min_rare_word = 6;

bool isPartOfWord(QChar c) {
    /* the apostrophes don't separate words, see normalised_words() */
    return c.isLetterOrNumber() || c.isMark() || c.isSurrogate() || c == u'\'' || c == QChar(0x2019) ||
           c == QChar(0x2018) || c == u'`';
}

/** @brief A word as somebody has written it */
struct WrittenWord {
    qsizetype begin = 0, size = 0;
    QString word; /**< In the form of the index */
};
/** @return Without what is several words, like in Chinese */
std::vector<WrittenWord> writtenWords(QStringView text) {
    std::vector<WrittenWord> ret;
    for (qsizetype i = 0; i < text.size();) {
        if (!isPartOfWord(text[i])) {
            i++;
            continue;
        }
        const qsizetype begin = i;
        while (i < text.size() && isPartOfWord(text[i])) i++;
        const QStringList words = normalised_words(text.sliced(begin, i - begin));
        if (words.size() == 1) ret.push_back({begin, i - begin, words.front()});
    }
    return ret;
}

/** @return The word as it is written in the names of a row, but small if the user has typed a small one */
QString spelledLike(const QString &word, const PlaceIndex::Row *row, bool is_small) {
    constexpr qsizetype max_names = 30, max_letters = 200;
    const QString other = is_small ? word : word.first(1).toUpper() + word.sliced(1);
    if (!row) return other;
    const QStringList names = row->names + QStringList{row->brand} + row->context;
    for (const QString &name : names.first(std::min(names.size(), max_names))) {
        const QStringView text = QStringView(name).first(std::min(name.size(), max_letters));
        for (const WrittenWord &written : writtenWords(text)) {
            if (written.word != word) continue;
            const QString ret = text.sliced(written.begin, written.size).toString();
            return is_small ? ret.toLower() : ret;
        }
    }
    return other;
}

/** @brief The words that a row has to have, see PlaceIndex::Word */
struct WantedWords {
    QStringList words;
    bool is_open = false; /**< The last one can go on */

    /** Whether a word of the row is the one with this number */
    bool fits(qsizetype i, const QString &word) const {
        return is_open && i + 1 == words.size() ? word.startsWith(words[i]) : word == words[i];
    }
    /** @param names The words of each name of the row */
    bool areIn(const std::vector<QStringList> &names) const {
        for (qsizetype i = 0; i < words.size(); i++) {
            const bool is_there = std::ranges::any_of(names, [&](const QStringList &name) {
                return std::ranges::any_of(name, [&](const QString &word) { return fits(i, word); });
            });
            if (!is_there) return false;
        }
        return !words.isEmpty();
    }
    /** The same, but one name needs all of them beside each other. For NameMatcher they aren't one word otherwise. */
    bool areTogetherIn(const std::vector<QStringList> &names) const {
        return !words.isEmpty() && std::ranges::any_of(names, [&](const QStringList &name) {
            for (qsizetype begin = 0; begin + words.size() <= name.size(); begin++) {
                qsizetype i = 0;
                while (i < words.size() && fits(i, name[begin + i])) i++;
                if (i == words.size()) return true;
            }
            return false;
        });
    }
};

/** The best one is the first. A rare word is often an error of the map itself, so a frequent one can have an error
 * more: "aberistwith" is Aberystwyth, although somebody has written "Aberystwith". */
auto order(const Spelling::Change &change) {
    const double rare = change.rows < min_rows_of_known_word ? error_penalty(2, true, false) - 0.1 : 0;
    return std::tuple(change.penalty + rare, -change.rows, change.words);
}

}  // namespace

Spelling::Spelling(
    const std::vector<std::shared_ptr<const Vocabulary>> &lists, const SearchWords &words, const SearchStop &stop)
    : m_lists(lists), m_words(words), m_stop(stop) {
    const auto add = [](QSet<QString> &to, const QString &phrase) {
        for (const QString &word : phrase.split(u' ')) to += word;
    };
    for (const QSet<QString> *phrases : {&words.near, &words.near_me, &words.open_now, &words.always_open}) {
        for (const QString &phrase : *phrases) add(m_special, phrase);
    }
    for (const auto &[phrase, ids] : words.category_phrases) add(m_categories, phrase);
}

bool Spelling::isSpecial(const QString &word, bool is_open) const {
    return m_special.contains(word) ||
           (is_open && std::ranges::any_of(m_special, [&](const QString &other) { return other.startsWith(word); }));
}

Vocabulary::Count Spelling::count(const QString &word) const {
    Vocabulary::Count ret;
    for (const auto &list : m_lists) {
        const Vocabulary::Count count = list->count(word, min_rows_of_known_word);
        ret.whole += count.whole;
        ret.beginning += count.beginning;
    }
    return ret;
}

bool Spelling::isKnown(const QString &word) const {
    if (m_categories.contains(word)) return true;
    /* "muenchen" is there as "munchen" */
    return std::ranges::any_of(m_words.alternatives(word), [this](const PlaceIndex::Word &other) {
        return count(other.text).whole >= min_rows_of_known_word;
    });
}

bool Spelling::isBeginning(const QString &word) const {
    return std::ranges::any_of(m_words.alternatives(word, true), [this](const PlaceIndex::Word &other) {
        return other.open && count(other.text).beginning > 0;
    });
}

const std::vector<Vocabulary::Similar> &Spelling::similar(
    const QString &word, int errors, bool is_open, std::size_t limit) const {
    const auto [known, is_new] = m_similar.try_emplace({word, errors, is_open, limit});
    std::vector<Vocabulary::Similar> &ret = known->second;
    if (!is_new || m_stop.isDue()) return ret;
    for (const auto &list : m_lists) {
        for (Vocabulary::Similar &found : list->similar(word, errors, is_open, limit)) {
            const auto same = std::ranges::find(ret, found.word, &Vocabulary::Similar::word);
            if (same == ret.end())
                ret.push_back(std::move(found));
            else
                same->rows += found.rows;
        }
    }
    return ret;
}

void Spelling::addChanges(std::vector<Change> &changes, const QueryWords &query, qsizetype i, Which which) const {
    const QString &word = query.words[i];
    /* "flat12" isn't a floor with a number */
    if (std::ranges::any_of(word, [](QChar c) { return c.isDigit(); })) return;
    const qsizetype size = query.words.size();
    const auto isOpen = [&](qsizetype last) { return query.last_is_open && last + 1 == size; };
    /* what was typed until now can be right, so nothing is changed before it is wrong */
    const auto mayGoOn = [&](qsizetype n) { return isOpen(n) && isBeginning(query.words[n]); };
    if (m_words.small_words.contains(word) || isSpecial(word, isOpen(i)) || mayGoOn(i)) return;
    if (which == Which::Rare && word.size() < min_rare_word) return;
    const bool is_known = isKnown(word);

    std::vector<Change> found;
    if (const int errors = allowed_errors(word); errors > 0 && (!is_known || which == Which::All)) {
        const int own_rows = count(word).whole;
        const bool is_open = isOpen(i) && word.size() >= min_unfinished_word;
        for (const Vocabulary::Similar &similar : this->similar(word, errors, is_open, max_similar)) {
            if (which != Which::All && similar.rows < own_rows * min_rows_factor) continue;
            if (which == Which::Rare && (!similar.has_first_letter || similar.is_longer || similar.errors > 1))
                continue;
            found.push_back(
                {i,
                 1,
                 {similar.word},
                 false,
                 similar.is_longer,
                 false,
                 error_penalty(similar.errors, similar.has_first_letter, similar.is_longer),
                 similar.rows});
        }
    }
    if (!is_known && which != Which::Rare) {
        /* "colwinbay" */
        const auto addParts = [&](const QString &first, const QString &second, double penalty, int rows) {
            found.push_back({i, 1, {first, second}, false, false, true, penalty, rows});
        };
        for (qsizetype n = min_part; n + min_part <= word.size() && word.size() <= max_split; n++) {
            const QString first = word.first(n), second = word.sliced(n);
            const int first_rows = count(first).whole, second_rows = count(second).whole;
            /* "barryisl", as long as the second word is still typed */
            const bool are_long = first.size() >= min_long_part && second.size() >= min_long_part;
            if (isOpen(i) && n >= min_first_part && first_rows >= min_rows_of_known_word && isBeginning(second))
                found.push_back({i, 1, {first, second}, true, false, !are_long, apart_penalty, first_rows});
            else if (are_long && first_rows >= min_rows_of_known_word && second_rows >= min_rows_of_known_word)
                found.push_back(
                    {i, 1, {first, second}, false, false, false, apart_penalty, std::min(first_rows, second_rows)});
            if (n >= min_right_part && first_rows >= min_rows_of_known_word && allowed_errors(second) > 0) {
                for (const auto &other : similar(second, 1, false, max_similar_part))
                    addParts(
                        first, other.word, error_penalty(1, other.has_first_letter, false),
                        std::min(first_rows, other.rows));
            }
            if (second.size() >= min_right_part && second_rows >= min_rows_of_known_word && allowed_errors(first) > 0) {
                for (const auto &other : similar(first, 1, false, max_similar_part))
                    addParts(
                        other.word, second, error_penalty(1, other.has_first_letter, false),
                        std::min(second_rows, other.rows));
            }
        }
    }
    if (i + 1 < size && which != Which::Rare && !isSpecial(query.words[i + 1], isOpen(i + 1)) && !mayGoOn(i + 1)) {
        /* "haverford wset", but also "port madog" */
        const QString together = word + query.words[i + 1];
        if (allowed_errors(together) > 0) {
            for (const auto &other : similar(together, 1, false, max_similar_part))
                found.push_back(
                    {i,
                     2,
                     {other.word},
                     false,
                     false,
                     false,
                     error_penalty(1, other.has_first_letter, false),
                     other.rows});
        }
    }
    std::ranges::sort(found, {}, order);
    if (found.size() > max_similar) found.resize(max_similar);
    std::ranges::move(found, std::back_inserter(changes));
}

std::optional<Spelling::Question> Spelling::question(const QueryWords &query, Which which) const {
    Question ret;
    for (qsizetype i = 0; i < query.words.size(); i++) addChanges(ret.changes, query, i, which);
    if (ret.changes.empty()) return std::nullopt;
    ret.typed = to_question(query, m_words, false);
    ret.question = ret.typed;
    /* the small words aren't in the question */
    const bool has_all = std::cmp_equal(ret.question.words.size(), query.words.size());
    std::size_t entry = 0;
    for (qsizetype i = 0; i < query.words.size(); i++) {
        if (!has_all && m_words.small_words.contains(query.words[i])) continue;
        for (const Change &change : ret.changes) {
            if (change.begin <= i && i < change.begin + change.count)
                ret.question.words[entry].push_back({change.words.join(u' '), change.is_open});
        }
        entry++;
    }
    return ret;
}

std::vector<Spelling::Change> Spelling::changesFor(
    const Question &question, const QueryWords &query, const PlaceIndex::Row &row) const {
    std::vector<QStringList> names;
    for (const QString &name : row.names + QStringList{row.brand} + row.context)
        names.push_back(normalised_words(name));
    const auto isTyped = [&](const PlaceIndex::Word &word) {
        return WantedWords{word.text.split(u' ', Qt::SkipEmptyParts), word.open}.areTogetherIn(names);
    };
    const auto isIn = [&](const Change &change) {
        const WantedWords wanted{change.words, change.is_open};
        return change.is_one_name ? wanted.areTogetherIn(names) : wanted.areIn(names);
    };
    const bool has_all = std::cmp_equal(question.typed.words.size(), query.words.size());
    std::vector<Change> ret;
    std::size_t entry = 0;
    for (qsizetype i = 0; i < query.words.size();) {
        if (!has_all && m_words.small_words.contains(query.words[i])) {
            i++;
            continue;
        }
        const auto &alternatives = question.typed.words[entry];
        const Change *best = nullptr;
        if (std::ranges::none_of(alternatives, isTyped)) {
            for (const Change &change : question.changes) {
                if (change.begin == i && (!best || order(change) < order(*best)) && isIn(change)) best = &change;
            }
            if (!best) return {};
            ret.push_back(*best);
        }
        const qsizetype end = i + (best ? best->count : 1);
        for (; i < end; i++) entry += has_all || !m_words.small_words.contains(query.words[i]);
    }
    return ret;
}

std::vector<Spelling::Change> Spelling::mostLikely(const QueryWords &query) const {
    std::vector<Change> ret;
    for (qsizetype i = 0; i < query.words.size();) {
        std::vector<Change> changes;
        addChanges(changes, query, i, Which::Unknown);
        std::erase_if(changes, [](const Change &change) {
            return change.is_open || change.is_longer || std::cmp_greater(change.words.size(), change.count);
        });
        const auto best = std::ranges::min_element(changes, {}, order);
        i += best == changes.end() ? 1 : best->count;
        if (best != changes.end()) ret.push_back(std::move(*best));
    }
    return ret;
}

QueryWords Spelling::apply(const QueryWords &query, const std::vector<Change> &changes) {
    QueryWords ret{.words = {}, .last_is_open = query.last_is_open};
    qsizetype copied = 0;
    for (const Change &change : changes) {
        ret.words += query.words.sliced(copied, change.begin - copied) + change.words;
        copied = change.begin + change.count;
    }
    ret.words += query.words.sliced(copied);
    if (copied == query.words.size() && !changes.empty()) ret.last_is_open = changes.back().is_open;
    return ret;
}

CorrectedText Spelling::apply(
    const QString &text, const QueryWords &query, const std::vector<Change> &changes, const PlaceIndex::Row *row) {
    CorrectedText ret;
    const std::vector<WrittenWord> written = writtenWords(text);
    std::size_t next = 0;
    qsizetype copied = 0;
    bool is_found = true;
    for (const Change &change : changes) {
        ret.penalty += change.penalty;
        const auto typed = std::span(query.words)
                               .subspan(static_cast<std::size_t>(change.begin), static_cast<std::size_t>(change.count));
        const auto rest = std::span(written).subspan(next);
        const auto same = std::ranges::search(rest, typed, {}, &WrittenWord::word);
        if (same.empty()) {
            is_found = false;
            continue;
        }
        const WrittenWord &first = same.front(), &last = same.back();
        next += static_cast<std::size_t>(same.end() - rest.begin());
        ret.text += QStringView(text).sliced(copied, first.begin - copied);
        QStringList words;
        for (const QString &word : change.words) words += spelledLike(word, row, !text[first.begin].isUpper());
        ret.text += words.join(u' ');
        copied = last.begin + last.size;
    }
    ret.text += QStringView(text).sliced(copied);
    if (is_found) return ret;
    /* the words are written in another way */
    QStringList words = normalised_words(text);
    for (const Change &change : changes) {
        const QStringList typed = query.words.sliced(change.begin, change.count);
        const auto same = std::ranges::search(words, typed);
        if (same.empty()) continue;
        const qsizetype begin = same.begin() - words.begin();
        words = words.first(begin) + change.words + words.sliced(begin + change.count);
    }
    ret.text = words.join(u' ');
    return ret;
}
