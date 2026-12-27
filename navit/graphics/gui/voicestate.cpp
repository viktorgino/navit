#include "voicestate.h"

void VoiceState::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    if (m_speech) disconnect(m_speech, nullptr, this, nullptr);
    m_navit = navit;
    m_speech = navit ? navit->getNavit().get_speech() : nullptr;
    if (m_speech) {
        connect(m_speech, &SpeechService::mutedChanged, this, &VoiceState::changed);
        connect(m_speech, &SpeechService::voicesChanged, this, &VoiceState::changed);
    }
    emit navitChanged();
    emit changed();
}
