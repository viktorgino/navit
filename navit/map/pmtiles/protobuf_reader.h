#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>

#include <QtEndian>

/**
 * @brief Reads a message in the wire format of Protocol Buffers, without copying anything
 *
 *     ProtobufReader message(data);
 *     while (message.next()) {
 *         if (message.field() == 1) text = message.bytes();
 *         else message.skip();
 *     }
 *     if (message.failed()) ...
 *
 * Nothing outside of the data is read, whatever it contains. After a mistake in the data next() returns `false`, and
 * all values are 0 or empty.
 */
class ProtobufReader {
   public:
    using Bytes = std::span<const unsigned char>;

    explicit ProtobufReader(Bytes data) : m_data(data) {}

    /** Go to the next field. Its value has to be read or skipped before the next call. */
    bool next() {
        if (m_failed || atEnd()) return false;
        const std::uint64_t key = varint();
        m_field = static_cast<int>(key >> 3 & 0x1fffffff);
        m_wire = static_cast<Wire>(key & 7);
        return !m_failed;
    }
    int field() const { return m_field; }

    /* The value of the field. It is a mistake if it has another type. */
    std::uint64_t number() { return is(Wire::Varint) ? varint() : 0; }
    std::int64_t signedNumber() { return zigzag(number()); }
    double fixed32() {
        const Bytes data = is(Wire::Fixed32) ? take(4) : Bytes();
        return data.empty() ? 0 : std::bit_cast<float>(qFromLittleEndian<quint32>(data.data()));
    }
    double fixed64() {
        const Bytes data = is(Wire::Fixed64) ? take(8) : Bytes();
        return data.empty() ? 0 : std::bit_cast<double>(qFromLittleEndian<quint64>(data.data()));
    }
    Bytes bytes() { return is(Wire::Bytes) ? take(varint()) : Bytes(); }
    void skip() {
        switch (m_wire) {
            case Wire::Varint:
                varint();
                break;
            case Wire::Fixed64:
                take(8);
                break;
            case Wire::Bytes:
                take(varint());
                break;
            case Wire::Fixed32:
                take(4);
                break;
            default:
                m_failed = true;
        }
    }

    /** @return The next number of a list of numbers without fields */
    std::uint64_t varint() {
        std::uint64_t ret = 0;
        for (int shift = 0; shift < 64 && !m_failed && !atEnd(); shift += 7) {
            const unsigned char byte = m_data[m_position++];
            ret |= static_cast<std::uint64_t>(byte & 0x7f) << shift;
            if (!(byte & 0x80)) return ret;
        }
        m_failed = true;
        return 0;
    }
    /** @return The number with a sign for one without it: 0, -1, 1, -2, ... */
    static std::int64_t zigzag(std::uint64_t value) {
        return static_cast<std::int64_t>(value >> 1) ^ -static_cast<std::int64_t>(value & 1);
    }

    bool atEnd() const { return m_position >= m_data.size(); }
    std::size_t left() const { return m_data.size() - m_position; }
    /** Whether there was a mistake in the data */
    bool failed() const { return m_failed; }

   private:
    enum class Wire { Varint = 0, Fixed64 = 1, Bytes = 2, Fixed32 = 5 };

    Bytes m_data;
    std::size_t m_position = 0;
    int m_field = 0;
    Wire m_wire = Wire::Varint;
    bool m_failed = false;

    bool is(Wire wire) {
        if (m_wire != wire) m_failed = true;
        return !m_failed;
    }
    Bytes take(std::uint64_t size) {
        if (m_failed || size > left()) {
            m_failed = true;
            return {};
        }
        const Bytes ret = m_data.subspan(m_position, static_cast<std::size_t>(size));
        m_position += ret.size();
        return ret;
    }
};
