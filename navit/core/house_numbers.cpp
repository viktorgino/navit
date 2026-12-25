#include "core/house_numbers.h"

#include <algorithm>
#include <cmath>
#include <vector>

/** More than that is an error in the map */
static constexpr int max_numbers = 10000;

/** The number at the beginning of a house number like `12a`, 0 if there is none */
static int to_number(const QString &text) {
    qsizetype digits = 0;
    while (digits < text.size() && digits < 9 && text[digits] >= u'0' && text[digits] <= u'9') digits++;
    return QStringView(text).left(digits).toInt();
}

int compare_house_numbers(QStringView a, QStringView b) {
    const auto is_digit = [](QChar c) { return c >= u'0' && c <= u'9'; };
    /** Takes the digits at the beginning. They can be more than fit into a number. */
    const auto take_number = [&](QStringView &text) {
        qsizetype size = 0;
        while (size < text.size() && is_digit(text[size])) size++;
        QStringView ret = text.first(size);
        text = text.sliced(size);
        while (ret.size() > 1 && ret.front() == u'0') ret = ret.sliced(1);
        return ret;
    };
    const QStringView whole_a = a, whole_b = b;
    while (!a.isEmpty() && !b.isEmpty()) {
        if (is_digit(a.front()) && is_digit(b.front())) {
            const QStringView first = take_number(a), second = take_number(b);
            if (first.size() != second.size()) return first.size() < second.size() ? -1 : 1;
            if (const int ret = first.compare(second)) return ret;
            continue;
        }
        if (a.front() != b.front()) {
            /* 12a is one house, and 12-14 are several ones */
            const auto rank = [&](QChar c) { return is_digit(c) ? 0 : c.isLetter() ? 1 : 2; };
            const int first = rank(a.front()), second = rank(b.front());
            if (first != second) return first - second;
            return a.front() < b.front() ? -1 : 1;
        }
        a = a.sliced(1);
        b = b.sliced(1);
    }
    if (a.isEmpty() != b.isEmpty()) return a.isEmpty() ? -1 : 1;
    /* only the zeros at the beginning are different */
    return whole_a.compare(whole_b);
}

HouseNumbers::Fit HouseNumbers::fitOf(const HouseNumber &number) const {
    if (number == first || number == last) return Fit::Yes;
    if (first.number == last.number) {
        /* 11a-11d, or 11-11c */
        const bool has_letter = number.number == first.number && number.letters.size() == 1;
        const bool is_between = has_letter && first.letters.size() <= 1 && last.letters.size() == 1 &&
                                first.letters.compare(number.letters) < 0 && number.letters.compare(last.letters) < 0;
        return is_between ? Fit::Yes : Fit::No;
    }
    /* what the letters at the ends mean doesn't matter: 57 is in 55-57a */
    if (!number.letters.isEmpty() || number.number < first.number || number.number > last.number) return Fit::No;
    const bool is_one_side = (last.number - first.number) % 2 == 0;
    return is_one_side && (number.number - first.number) % 2 != 0 ? Fit::OtherSide : Fit::Yes;
}

std::vector<HouseNumbers> split_house_numbers(QStringView entry) {
    const auto is_digit = [](QChar c) { return c >= u'0' && c <= u'9'; };
    const auto are_letters = [](QStringView text) {
        /* a longer one is a word, like in `4 New Buildings` */
        constexpr qsizetype max_letters = 3;
        return text.size() <= max_letters && std::ranges::all_of(text, [](QChar c) { return c.isLetter(); });
    };
    const auto parse = [&](QStringView text) -> std::optional<HouseNumber> {
        constexpr qsizetype max_digits = 9;
        const qsizetype digits = std::ranges::find_if_not(text, is_digit) - text.begin();
        if (!digits || digits > max_digits || !are_letters(text.sliced(digits))) return std::nullopt;
        return HouseNumber{text.first(digits).toInt(), text.sliced(digits)};
    };
    const auto is_separator = [](QChar c) { return QStringView(u";,/&+.").contains(c); };
    const auto is_dash = [](QChar c) { return c == u'-' || (c >= QChar(0x2010) && c <= QChar(0x2015)); };
    /** @return Where the sign between two numbers is and how long it is, nothing if there is none */
    const auto sign_of = [&](QStringView text) -> std::pair<qsizetype, qsizetype> {
        const qsizetype dash = std::ranges::find_if(text, is_dash) - text.begin();
        if (dash < text.size()) return {dash, 1};
        for (const QStringView word : {QStringView(u"to"), QStringView(u"bis")}) {
            const qsizetype at = text.indexOf(word), end = at + word.size();
            /* 12bis is a number */
            if (at > 0 && end < text.size() && is_digit(text[end])) return {at, word.size()};
        }
        return {text.size(), 0};
    };

    std::vector<HouseNumbers> ret;
    std::optional<HouseNumber> before; /* the A of 14A/B */
    while (!entry.isEmpty()) {
        const QStringView one = entry.first(std::ranges::find_if(entry, is_separator) - entry.begin());
        entry = entry.sliced(std::min(one.size() + 1, entry.size()));
        /** `B` alone goes on from another number */
        const auto parse_after = [&](QStringView text, const std::optional<HouseNumber> &other) {
            const bool is_letter = other && text.size() == 1 && text.front().isLetter();
            return is_letter ? std::optional(HouseNumber{other->number, text}) : parse(text);
        };
        const auto [at, size] = sign_of(one);
        const std::optional<HouseNumber> first = parse_after(one.first(at), before);
        before = first;
        if (!first) continue;
        if (!size) {
            ret.push_back({*first, *first});
            continue;
        }
        const std::optional<HouseNumber> last = parse_after(one.sliced(at + size), first);
        /* the rest is something else, like in `4-6 Unit 2` */
        if (!last) continue;
        before = last;
        if (first->number <= last->number) {
            ret.push_back({*first, *last});
            continue;
        }
        /* From the other end of the street. But 113-5 are 113 to 115, and not everything from 5 on. */
        constexpr int max_falling = 50;
        const bool is_falling = first->number - last->number <= max_falling;
        ret.push_back(is_falling ? HouseNumbers{*last, *first} : HouseNumbers{*first, *first});
    }
    return ret;
}

std::optional<HouseNumberRange> HouseNumberRange::parse(const QString &text, int increment, bool with_ends) {
    if (text.isEmpty()) return std::nullopt;
    const qsizetype separator = text.indexOf(u'-');
    HouseNumberRange ret{.first = text, .last = text, .increment = std::max(increment, 1), .with_ends = with_ends};
    if (separator >= 0) {
        ret.first = text.left(separator);
        ret.last = text.mid(separator + 1);
    }
    if (to_number(ret.first) > to_number(ret.last)) {
        std::swap(ret.first, ret.last);
        ret.reversed = true;
    }
    return ret;
}

QStringList HouseNumberRange::numbers() const {
    QStringList ret;
    if (with_ends && !first.isEmpty()) ret << first;
    const int end = to_number(last);
    for (int number = to_number(first) + increment; number < end && ret.size() < max_numbers; number += increment)
        ret << QString::number(number);
    if (with_ends && !last.isEmpty() && last != first) ret << last;
    return ret;
}

std::optional<Point2i> HouseNumberRange::position(const QString &number, std::span<const Point2i> line) const {
    if (line.empty()) return std::nullopt;

    /* the buildings are in the middle of parts with the same length */
    int count = to_number(last) - to_number(first);
    int index = reversed ? to_number(last) - to_number(number) : to_number(number) - to_number(first);
    if (!count) {
        count = 2;
        index = 1;
    }
    const double part = (index + increment / 2.0) / (count + increment);

    std::vector<double> lengths;
    double sum = 0;
    for (size_t i = 0; i + 1 < line.size(); i++) {
        lengths.push_back(
            std::hypot(static_cast<double>(line[i + 1].x) - line[i].x, static_cast<double>(line[i + 1].y) - line[i].y));
        sum += lengths.back();
    }
    double remaining = sum * std::clamp(part, 0.0, 1.0);
    for (size_t i = 0; i < lengths.size(); i++) {
        if (remaining > lengths[i] && i + 1 < lengths.size()) {
            remaining -= lengths[i];
            continue;
        }
        const double t = lengths[i] > 0 ? std::min(remaining / lengths[i], 1.0) : 0;
        return Point2i{
            static_cast<int>(std::lround(line[i].x + (static_cast<double>(line[i + 1].x) - line[i].x) * t)),
            static_cast<int>(std::lround(line[i].y + (static_cast<double>(line[i + 1].y) - line[i].y) * t))};
    }
    return line.front();
}
