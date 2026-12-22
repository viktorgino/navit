#pragma once

#include <QThread>

class QSoundEffect;

/**
 * @brief The sound of a warning
 *
 * It has its own thread, because the connection to the sound card can take a while.
 */
class WarningSound {
   public:
    WarningSound();
    ~WarningSound();

    /** Returns at once */
    void play();

   private:
    QThread m_thread;
    QObject *m_context;               /**< Belongs to the thread, which deletes it at its end */
    QSoundEffect *m_effect = nullptr; /**< Only for the thread */
};
