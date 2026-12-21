#pragma once

#include <string_view>

#include <QElapsedTimer>
#include <QList>
#include <QLoggingCategory>
#include <QString>

#include "debug.h"

/* The categories are called navit.core, navit.graphics and so on. The C code uses them too, see dbg(). */
Q_DECLARE_LOGGING_CATEGORY(lcCore)
Q_DECLARE_LOGGING_CATEGORY(lcGraphics)
Q_DECLARE_LOGGING_CATEGORY(lcGui)
Q_DECLARE_LOGGING_CATEGORY(lcMap)
Q_DECLARE_LOGGING_CATEGORY(lcVehicle)
Q_DECLARE_LOGGING_CATEGORY(lcTrack)
Q_DECLARE_LOGGING_CATEGORY(lcRoute)
Q_DECLARE_LOGGING_CATEGORY(lcNavigation)
Q_DECLARE_LOGGING_CATEGORY(lcSearch)
Q_DECLARE_LOGGING_CATEGORY(lcTraffic)
Q_DECLARE_LOGGING_CATEGORY(lcConfig)
Q_DECLARE_LOGGING_CATEGORY(lcProfile) /**< Results of ScopedTimer */

namespace NavitLogging {

/** What should be logged by a part of the application */
struct Level {
    /**
     * A category like "navit.map" or a pattern like "qt.qml.*". The names of the original configuration can be used as
     * well: "global" and "navit" are all categories of Navit, "map" and "map_binfile" are the same as "navit.map".
     */
    QString name;
    dbg_level level = lvl_warning;
};

/**
 * @brief Set up the format of the messages and connect dbg() with the categories
 *
 * Messages are also written to the file that is set with the environment variable NAVIT_LOGFILE.
 */
void init();

/**
 * @brief Set what is logged
 *
 * Later entries have priority, but patterns never have priority over single categories. The environment variable
 * QT_LOGGING_RULES has priority over everything that is set here.
 */
void setLevels(const QList<Level> &levels);

/** Write the time in front of each message */
void setTimestamps(bool enabled);

/**
 * @brief Append all messages to a file, additionally to where they are written anyway
 *
 * @param path An empty string to stop that
 * @return false if the file can't be written
 */
bool setLogFile(const QString &path);

/** Log where the program was if it crashes. The crash is still handled by the system afterwards. */
void setCrashHandler(bool enabled);

/** The category that is used for the messages of a source file */
const QLoggingCategory &categoryOfFile(const char *path);

}  // namespace NavitLogging

/**
 * @brief Logs how long it takes until the end of the block
 *
 * This is only done if the category navit.profile is enabled for debug messages.
 */
class ScopedTimer {
    Q_DISABLE_COPY_MOVE(ScopedTimer)

    std::string_view m_name;
    QElapsedTimer m_timer;

   public:
    /** @param name What is measured, has to exist until the end of the block */
    explicit ScopedTimer(std::string_view name) : m_name(name) {
        if (lcProfile().isDebugEnabled()) m_timer.start();
    }
    ~ScopedTimer() {
        if (m_timer.isValid()) {
            qCDebug(
                lcProfile, "%.*s: %.3f ms", static_cast<int>(m_name.size()), m_name.data(),
                m_timer.nsecsElapsed() / 1e6);
        }
    }
};
