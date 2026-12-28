#include "voicestate.h"

void VoiceState::setNavit(NavitController *navit) {
    if (m_navit == navit) return;
    if (m_speech) disconnect(m_speech, nullptr, this, nullptr);
    if (m_voices) disconnect(m_voices, nullptr, this, nullptr);
    m_navit = navit;
    m_speech = navit ? navit->getNavit().get_speech() : nullptr;
    m_voices = navit ? navit->getNavit().getVoiceManager() : nullptr;
    if (m_speech) {
        connect(m_speech, &SpeechService::mutedChanged, this, &VoiceState::changed);
        connect(m_speech, &SpeechService::voicesChanged, this, &VoiceState::changed);
    }
#ifdef NAVIT_USE_MAP_MANAGER
    if (m_voices) connect(m_voices, &VoiceManager::useChanged, this, &VoiceState::changed);
#endif
    emit navitChanged();
    emit changed();
}

QString VoiceState::name() const {
#ifdef NAVIT_USE_MAP_MANAGER
    if (!m_voices || !m_voices->isEnabled()) return {};
    if (m_voices->use() == VoiceUse::Speaks) {
        if (const std::optional<NaturalVoice> voice = m_voices->voice(m_voices->chosen())) return voice->name;
    }
    return m_voices->hasSystemVoice() ? tr("Voice of the system") : tr("None");
#else
    return {};
#endif
}
