#pragma once

#include <memory>
#include <vector>

#include <QDateTime>
#include <QFile>
#include <QString>
#include <QStringList>

#include "core/core_thread.h"
#include "core/position.h"
#include "navit_core_export.h"

struct NavitLogConfig;
class QIODevice;

/**
 * @brief Read a recorded track, either GPX or NMEA
 *
 * @param[out] error Why the file couldn't be read completely, can be `nullptr`
 * @return Everything until the first mistake. The speed and the direction are calculated if the file doesn't have them.
 */
NAVIT_CORE_EXPORT std::vector<PositionRecord> read_track(
    QIODevice &file, bool ignoreChecksum = false, QString *error = nullptr);

/**
 * @brief Records where a vehicle was, as GPX or NMEA
 *
 * Writes as seldom as possible, because each time wears out the flash memory of embedded devices. The file is complete
 * every time after it was written.
 */
class NAVIT_CORE_EXPORT TrackLog {
   public:
    /** @return `nullptr` if it isn't enabled or not supported */
    static std::unique_ptr<TrackLog> create(const NavitLogConfig &config);

    /** Writes everything that is left */
    ~TrackLog();
    TrackLog(const TrackLog &) = delete;
    TrackLog &operator=(const TrackLog &) = delete;

    /** @param profile Name of the vehicle profile */
    void add(const PositionRecord &record, const QString &profile);

    void flush();

    /** Get the path of the current file, empty as long as nothing was written */
    QString fileName() const { return m_file.fileName(); }

    /**
     * @brief Get the name of a file from the configuration
     *
     * @param pattern Can have the variables of strftime (%Y %y %m %d %H %M %S %j) and the number %i, or %%i as in older
     *                configurations
     * @param[out] numbered Whether it has a number, which is still in the result as %i
     */
    static QString expandPattern(const QString &pattern, const QDateTime &time, bool *numbered = nullptr);

   private:
    enum class Format { Gpx, Nmea };

    TrackLog(Format format, const NavitLogConfig &config);

    const Format m_format;
    const QString m_pattern;
    const QStringList m_attributes; /**< What to write, everything if it is empty */
    const int m_flushSize;          /**< In bytes */
    const int m_flushTime;          /**< In seconds */

    QString m_name; /**< m_pattern at the time when the file was opened */
    QFile m_file;
    QByteArray m_buffer; /**< What isn't in the file yet */
    bool m_failed = false;
    bool m_newSegment = false; /**< There was no position for some time */
    CoreTimer m_timer{[this] { flush(); }};

    bool open();
    bool has(const char *attribute) const;
    QByteArray toGpx(const PositionRecord &record, const QString &profile) const;
};
