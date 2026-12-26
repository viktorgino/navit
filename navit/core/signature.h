#pragma once

#include <vector>

#include <QByteArray>

#include "navit_core_export.h"

/**
 * @brief Who has made a map package or the list of all maps
 *
 * A signature is Ed25519 (RFC 8032) over the exact bytes of a file. It has 64 bytes, and the public key 32.
 */
namespace Signature {

inline constexpr int size = 64;
inline constexpr int key_size = 32;

/** @brief Whether a signature fits to the data. `false` if it or the key has the wrong size.
 *
 * Keys that aren't good ones aren't noticed. Who makes maps with such a key only harms himself. */
NAVIT_CORE_EXPORT bool fits(const QByteArray &data, const QByteArray &signature, const QByteArray &key);

/**
 * @brief The public keys of Navit itself
 *
 * There are several, so that a new one can be used before the old one is dropped. **No maps are published yet, so there
 * is none.** They are only here: no setting, no package and no server can add one.
 */
NAVIT_CORE_EXPORT const std::vector<QByteArray> &knownKeys();

}  // namespace Signature
