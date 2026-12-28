#pragma once

#include <QString>
#include <QStringList>

#include "core/voice_package.h"
#include "navit_core_export.h"

/**
 * @brief The program that speaks with a VoicePackage, see docs/development/speech_engine.rst
 *
 * It isn't a part of Navit or of a voice, and nothing here ever loads one. Somebody has to install it.
 */
struct NAVIT_CORE_EXPORT VoiceEngine {
    /** What it is called where Navit looks for it */
    static constexpr const char *programName = "navit-voice-engine";

    QString program;       /**< With its path, empty if there is none */
    QStringList arguments; /**< Before the ones for the voice */

    bool isEmpty() const { return program.isEmpty(); }
    /** @return All arguments to speak with this voice */
    QStringList argumentsFor(const VoicePackage &voice) const;

    /**
     * @brief Look for it. This waits for the disk.
     *
     * The first one of these is used:
     * - the one of the configuration, also if it isn't there: whoever has set it doesn't want another one
     * - in the folder, `navit-voice-engine` or an environment of Python together with `piper_engine.py`
     * - `navit-voice-engine` in one of the folders of PATH
     *
     * @param folder Must not be one where voices are written
     */
    static VoiceEngine find(const VoiceEngine &configured, const QString &folder);

    bool operator==(const VoiceEngine &) const = default;
};
