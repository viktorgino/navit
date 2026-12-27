#pragma once

#include <QObject>
#include <QPointer>
#include <QtQml/qqmlregistration.h>

#include "core/speech.h"
#include "navitcontroller.h"

/** @brief Whether the driver hears the voice, for QML. SpeechService belongs to the thread of the interface, too. */
class VoiceState : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    /** Whether there is a voice at all */
    Q_PROPERTY(bool available READ isAvailable NOTIFY changed)
    /** Navit remembers it until the next start */
    Q_PROPERTY(bool muted READ isMuted WRITE setMuted NOTIFY changed)

   public:
    using QObject::QObject;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);

    bool isAvailable() const { return m_speech && m_speech->hasVoice(); }
    bool isMuted() const { return m_speech && m_speech->isMuted(); }
    void setMuted(bool muted) {
        if (m_speech) m_speech->setMuted(muted);
    }

   signals:
    void navitChanged();
    void changed();

   private:
    QPointer<NavitController> m_navit;
    QPointer<SpeechService> m_speech;
};
