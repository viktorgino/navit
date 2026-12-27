#pragma once

#include <cstddef>
#include <memory>
#include <span>

#include <QString>
#include <QStringList>

#include "navit_core_export.h"

/**
 * @brief A file whose content is in the memory, and that may vanish while it is used
 *
 * The system reads the parts of such a file when somebody looks at them. If it can't do that, because the card or the
 * stick was pulled out, it normally ends the program: there is no function that could return an error. Here the content
 * becomes zeros instead, and hasFailed() tells it. So:
 * - Whoever reads the content has to expect that it is zero from one moment to the next, also between checking a value
 *   and using it. A smaller number than the checked one must not do harm.
 * - A result is only right if hasFailed() is still `false` after it was made.
 *
 * On Linux and macOS only the pages that can't be read are zero, on Windows all of them from then on. It has to be
 * opened again to get the real content.
 *
 * Can be used by any thread.
 */
class NAVIT_CORE_EXPORT MappedFile {
   public:
    /** @return `nullptr` if there is no such file, if it is empty, or if the address space is too small */
    static std::unique_ptr<MappedFile> open(const QString &path, QString *error = nullptr);
    ~MappedFile();
    MappedFile(const MappedFile &) = delete;
    MappedFile &operator=(const MappedFile &) = delete;

    const QString &path() const { return m_path; }
    std::span<const std::byte> data() const { return m_data; }
    /** @return Whether a part couldn't be read, it stays so. Costs nothing. */
    bool hasFailed() const;

    /**
     * @return The open files with a part that couldn't be read. Only the last one that was opened counts if there are
     * several with the same path, because the others are only there until nobody needs them any more.
     */
    static QStringList failures();

   private:
    MappedFile() = default;

    QString m_path;
    std::span<const std::byte> m_data;
    int m_range = -1; /**< Where the handler of the failures finds it */
    bool m_is_told = false;
};
