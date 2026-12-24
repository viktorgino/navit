#include "core/vocabulary.h"

#include <algorithm>
#include <bit>
#include <map>
#include <tuple>

#include "core/search_ranking.h"

std::shared_ptr<const Vocabulary> Vocabulary::read(const PlaceIndex &index, const SearchStop &stop) {
    return read(index, stop, Limits());
}

std::shared_ptr<const Vocabulary> Vocabulary::read(
    const PlaceIndex &index, const SearchStop &stop, const Limits &limits) {
    auto ret = std::make_shared<Vocabulary>();
    int min_rows = 0;
    bool is_sorted = true;
    const bool is_complete = index.vocabulary(
        [&](QStringView word, int rows) {
            if (word.isEmpty() || word.size() > max_letters || rows < min_rows) return;
            ret->add(word, rows);
            const std::size_t size = ret->m_entries.size();
            is_sorted =
                is_sorted && (size < 2 || ret->textOf(ret->m_entries[size - 2]) < ret->textOf(ret->m_entries.back()));
            if (size > limits.words || static_cast<std::size_t>(ret->m_text.size()) > limits.bytes)
                min_rows = ret->shrink(limits);
        },
        stop);
    if (!is_complete) return nullptr;
    if (!is_sorted) std::ranges::sort(ret->m_entries, {}, [&](const Entry &entry) { return ret->textOf(entry); });
    ret->m_entries.shrink_to_fit();
    ret->m_text.squeeze();
    return ret;
}

void Vocabulary::add(QStringView word, int rows) {
    const QByteArray text = word.toUtf8();
    m_entries.push_back(
        {.letters = letters_of(word),
         .begin = static_cast<quint32>(m_text.size()),
         .rows = rows,
         .bytes = static_cast<quint8>(text.size()),
         .size = static_cast<quint8>(word.size())});
    m_text += text;
}

int Vocabulary::shrink(const Limits &limits) {
    struct Sum {
        std::size_t words = 0, bytes = 0;
    };
    std::map<int, Sum, std::greater<>> by_rows;
    for (const Entry &entry : m_entries) {
        Sum &sum = by_rows[entry.rows];
        sum.words++;
        sum.bytes += entry.bytes;
    }
    /* half of it, so that this isn't needed again for the next word */
    Sum kept;
    int min_rows = by_rows.begin()->first + 1;
    for (const auto &[rows, sum] : by_rows) {
        kept.words += sum.words;
        kept.bytes += sum.bytes;
        if (kept.words > limits.words / 2 || kept.bytes > limits.bytes / 2) break;
        min_rows = rows;
    }
    QByteArray text;
    text.reserve(m_text.capacity());
    std::erase_if(m_entries, [&](const Entry &entry) { return entry.rows < min_rows; });
    for (Entry &entry : m_entries) {
        const QByteArrayView word = textOf(entry);
        entry.begin = static_cast<quint32>(text.size());
        text += word;
    }
    m_text = std::move(text);
    return min_rows;
}

std::size_t Vocabulary::memory() const {
    return m_entries.capacity() * sizeof(Entry) + static_cast<std::size_t>(m_text.capacity());
}

Vocabulary::Count Vocabulary::count(QStringView word, int enough) const {
    const QByteArray text = word.toUtf8();
    auto entry = std::ranges::lower_bound(
        m_entries, QByteArrayView(text), {}, [this](const Entry &other) { return textOf(other); });
    Count ret;
    if (entry != m_entries.end() && textOf(*entry) == QByteArrayView(text)) ret.whole = (entry++)->rows;
    for (; entry != m_entries.end() && ret.beginning < enough && textOf(*entry).startsWith(text); ++entry)
        ret.beginning += std::min(entry->rows, enough);
    return ret;
}

std::vector<Vocabulary::Similar> Vocabulary::similar(
    QStringView word, int errors, bool is_open, std::size_t limit) const {
    std::vector<Similar> ret;
    if (errors <= 0 || word.isEmpty() || word.size() > max_letters || limit == 0) return ret;
    const quint32 letters = letters_of(word);
    const auto order = [](const Similar &similar) {
        /* the unfinished one isn't as sure, but better than one with another error */
        const int cost = similar.errors * 10 + (similar.has_first_letter ? 0 : 5) + (similar.is_longer ? 7 : 0);
        return std::tuple(cost, -similar.rows, QStringView(similar.word));
    };
    for (const Entry &entry : m_entries) {
        /* a wrong letter changes two bits */
        if (entry.size + errors < word.size() || std::popcount(letters & ~entry.letters) > errors) continue;
        const bool can_be_whole =
            entry.size <= word.size() + errors && std::popcount(entry.letters & ~letters) <= errors;
        const bool can_be_longer = is_open && entry.size > word.size();
        if (!can_be_whole && !can_be_longer) continue;

        Similar found{.word = QString::fromUtf8(textOf(entry)), .rows = entry.rows};
        if (found.word == word) continue;
        found.errors = can_be_whole ? edit_distance(word, found.word, errors) : errors + 1;
        if (found.errors > errors && can_be_longer) {
            const int most = std::min(errors, max_errors_of_beginning);
            found.errors = edit_distance(word, found.word, most, true);
            if (found.errors > most) continue;
            found.is_longer = true;
        }
        if (found.errors > errors) continue;
        found.has_first_letter = found.word.front() == word.front();
        ret.push_back(std::move(found));
        /* only the best ones are kept, a file can be made so that all of its words are similar */
        if (ret.size() < 2 * limit + 64) continue;
        std::ranges::nth_element(ret, ret.begin() + static_cast<std::ptrdiff_t>(limit), {}, order);
        ret.resize(limit);
    }
    std::ranges::sort(ret, {}, order);
    if (ret.size() > limit) ret.resize(limit);
    return ret;
}
