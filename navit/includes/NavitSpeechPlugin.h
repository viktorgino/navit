#pragma once

#include <QtPlugin>

struct attr;
struct speech_methods;
struct speech_priv;

/** Implemented by the plugins for speech output, see PluginRegistry */
class NavitSpeechFactory {
   public:
    virtual ~NavitSpeechFactory() = default;
    /**
     * @brief Create a speech output
     *
     * @param meth Receives the functions of the speech output, see speech.h
     * @return The private data of the speech output, `nullptr` on failure
     */
    virtual struct speech_priv *create(struct speech_methods *meth, struct attr **attrs, struct attr *parent) = 0;
};
#define NavitSpeechFactory_iid "navit.NavitSpeechFactory"
Q_DECLARE_INTERFACE(NavitSpeechFactory, NavitSpeechFactory_iid)
