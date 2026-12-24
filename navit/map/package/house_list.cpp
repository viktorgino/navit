#include "house_list.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace {

constexpr int version = 1;
/** Of a position in the list, about 1 m. The street has a more exact one. */
constexpr int units_per_step = 10;
constexpr int steps_per_degree = 100000;

/* the lowest two bits of the first number of a house */
constexpr std::uint32_t kind_letter = 1;
constexpr std::uint32_t kind_estimated = 2;
constexpr std::uint32_t kind_text = 3;

/** @brief Reads the numbers one after the other, there are only zeros after the first mistake */
class ListReader {
   public:
    explicit ListReader(std::span<const unsigned char> data) : m_data(data) {}

    bool isAtEnd() const { return m_data.empty(); }
    bool failed() const { return m_failed; }

    unsigned char byte() {
        const std::span<const unsigned char> ret = bytes(1);
        return ret.empty() ? 0 : ret[0];
    }
    std::span<const unsigned char> bytes(std::size_t count) {
        if (count > m_data.size()) {
            m_failed = true;
            m_data = {};
            return {};
        }
        const std::span<const unsigned char> ret = m_data.first(count);
        m_data = m_data.subspan(count);
        return ret;
    }
    /** 7 bits in each byte, the lowest ones first */
    std::uint32_t number() {
        std::uint64_t ret = 0;
        for (int shift = 0; shift < 35; shift += 7) {
            const unsigned char part = byte();
            ret |= std::uint64_t(part & 0x7f) << shift;
            if (part < 0x80) {
                if (ret > UINT32_MAX) break;
                return static_cast<std::uint32_t>(ret);
            }
        }
        m_failed = true;
        return 0;
    }
    /** 0, -1, 1, -2, 2 and so on */
    qint64 difference() {
        const std::uint32_t value = number();
        return value & 1 ? -qint64(value / 2) - 1 : qint64(value / 2);
    }

   private:
    std::span<const unsigned char> m_data;
    bool m_failed = false;
};

/** Rounds down, also below zero */
qint64 toSteps(qint64 position) { return position / units_per_step - (position % units_per_step < 0 ? 1 : 0); }

bool isLetter(unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

}  // namespace

std::optional<std::vector<PlaceIndex::House>> HouseList::read() const {
    ListReader reader(data);
    /* it can't be longer than the houses that have one */
    if (reader.byte() != version || postcodes.count(u'|') >= max_houses) return std::nullopt;
    const QStringList codes = postcodes.isEmpty() ? QStringList() : postcodes.split(u'|');

    std::vector<PlaceIndex::House> ret;
    qint64 number = 0;
    qint64 y = toSteps(lat), x = toSteps(lng);
    while (!reader.isAtEnd()) {
        if (ret.size() == max_houses) return std::nullopt;
        PlaceIndex::House house;
        house.street = street;
        const std::uint32_t head = reader.number();
        const std::uint32_t kind = head & 3;
        number += head >> 2;
        if (number > INT32_MAX) return std::nullopt;
        if (kind == kind_text) {
            const std::span<const unsigned char> text = reader.bytes(reader.byte());
            /* a program that makes packages can have cut it in the middle of a character */
            house.number = QString::fromUtf8(reinterpret_cast<const char *>(text.data()), qsizetype(text.size()));
            if (house.number.isEmpty() || head != kind_text) return std::nullopt;
        }
        else {
            house.number = QString::number(number);
            if (kind == kind_letter) {
                const unsigned char letter = reader.byte();
                if (!isLetter(letter)) return std::nullopt;
                house.number += QLatin1Char(static_cast<char>(letter));
            }
            house.estimated = kind == kind_estimated;
        }
        y += reader.difference();
        x += reader.difference();
        if (std::abs(y) > 90 * steps_per_degree || std::abs(x) > 180 * steps_per_degree) return std::nullopt;
        house.position = {double(y) / steps_per_degree, double(x) / steps_per_degree};
        const std::uint32_t postcode = reader.number();
        if (reader.failed() || postcode > static_cast<std::size_t>(codes.size())) return std::nullopt;
        if (postcode) house.postcode = codes[static_cast<qsizetype>(postcode) - 1];
        ret.push_back(std::move(house));
    }
    return ret;
}
