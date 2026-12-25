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
