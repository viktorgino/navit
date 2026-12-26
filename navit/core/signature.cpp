#include "core/signature.h"

#include <monocypher-ed25519.h>

static const std::uint8_t *bytes_of(const QByteArray &data) {
    return reinterpret_cast<const std::uint8_t *>(data.constData());
}

bool Signature::fits(const QByteArray &data, const QByteArray &signature, const QByteArray &key) {
    if (signature.size() != size || key.size() != key_size) return false;
    return crypto_ed25519_check(
               bytes_of(signature), bytes_of(key), bytes_of(data), static_cast<std::size_t>(data.size())) == 0;
}

const std::vector<QByteArray> &Signature::knownKeys() {
    /* In hexadecimal: QByteArray::fromHex("…"). The public part only, and never the key of a test. */
    static const std::vector<QByteArray> keys{};
    return keys;
}
