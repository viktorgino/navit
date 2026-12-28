#pragma once

#include <memory>

#include <QString>
#include <QStringList>

#include "NavitSpeechPlugin.h"
#include "core/speech_player.h"
#include "navit_core_export.h"

class QProcess;

/** The voices that are part of Navit */
namespace SpeechBackends {

/** Says nothing, it only writes the texts to the log */
NAVIT_CORE_EXPORT std::unique_ptr<NavitSpeechBackend> createNull();
/**
 * @brief The voice of the operating system
 *
 * @param engine Of QTextToSpeech, empty for the usual one
 * @return The one of createNull() if there is none
 */
NAVIT_CORE_EXPORT std::unique_ptr<NavitSpeechBackend> createQt(const QString &engine = {});
/**
 * @brief Starts a program for each text, like espeak-ng
 *
 * @param command "%s" is replaced by the text. No shell sees it.
 */
NAVIT_CORE_EXPORT std::unique_ptr<NavitSpeechBackend> createCommand(const QString &command);
/**
 * @brief A program that runs all the time and returns the sound, see ProcessSpeechBackend
 *
 * @param output See SpeechPlayer::create()
 * @return `nullptr` if nothing can play it
 */
NAVIT_CORE_EXPORT std::unique_ptr<NavitSpeechBackend> createProcess(
    const QString &program, const QStringList &arguments, const QString &output);
/**
 * @brief Plays one sound for each text, to hear a sample of a voice
 *
 * @param output See SpeechPlayer::create()
 * @return `nullptr` if nothing can play it
 */
NAVIT_CORE_EXPORT std::unique_ptr<NavitSpeechBackend> createSound(
    const SoundFormat &format, const QByteArray &samples, const QString &output);
/**
 * @brief Let a backend work on a thread of its own, for one that starts programs or plays sound
 *
 * Even to start a program can take a while. It isn't waited for when the backend is destroyed, only for its end.
 */
NAVIT_CORE_EXPORT std::unique_ptr<NavitSpeechBackend> onOwnThread(std::unique_ptr<NavitSpeechBackend> backend);

/** Start a program that ends together with Navit, also if Navit crashes. The end isn't needed otherwise. */
NAVIT_CORE_EXPORT void startWithNavit(QProcess &process);

}  // namespace SpeechBackends
