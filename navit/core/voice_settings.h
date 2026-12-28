#pragma once

#include <map>
#include <vector>

#include <QString>

#include "core/map_store.h"
#include "core/voice_catalog.h"
#include "navit_core_export.h"

/** @brief What the user has chosen for the natural voices */
struct NAVIT_CORE_EXPORT VoiceSettings {
    enum class Wish { Queued, Paused, Failed };
    /** A voice that is being installed */
    struct Wanted {
        OfferedVoice offer;
        Wish wish = Wish::Queued;
        MapFailure failure = MapFailure::None;
    };
    struct Build {
        QString id;
        qint64 build = 0;
        bool operator==(const Build &) const = default;
    };

    std::map<QString, QString> chosen; /**< The id of a voice, by the main language of the prompts like "en" */
    /** The last chosen voice that was ready to speak, by the same language. It is needed if the chosen one never is. */
    std::map<QString, Build> last_ready;
    double speed = 0;           /**< See SpeechService::setSpeed() */
    std::vector<Wanted> wanted; /**< In the order in which they are loaded */

    /** @brief Read a small file. What is missing or wrong in it is as if the user hadn't chosen it. */
    static VoiceSettings read(const QString &file);
    /** @brief Write it, waits for the disk */
    bool write(const QString &file) const;

    /** @return The file of Navit, beside the one with the saved places */
    static QString defaultFile();
};
