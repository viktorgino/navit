#pragma once

#include <chrono>

#include <QMetaType>
#include <QtGlobal>

/** How soon the driver needs a prompt, the most urgent one is the last */
enum class PromptUrgency {
    Notice, /**< Isn't about a maneuver, or the user wants to hear it again */
    Early,  /**< There is a lot of time until the maneuver */
    Near,   /**< The driver should get ready for it */
    Now,    /**< It has to be done now, everything else can wait */
};

/**
 * @brief What SpeechService has to know about a prompt besides its text
 *
 * A prompt is only of use at one place of the way. If the voice is busy, it may be too late when it gets to it.
 */
struct PromptInfo {
    using Time = std::chrono::milliseconds;
    static constexpr Time unlimited = Time::max();

    PromptUrgency urgency = PromptUrgency::Notice;
    /** The maneuver that it is about, see Navigation::placeAhead(). 0 if there is none. */
    quint64 place = 0;
    /** Until the vehicle is there, at the speed that it has now. The driver has to know it before that. */
    Time timeLeft = unlimited;
    /** It is still true when the route is gone: the vehicle has arrived */
    bool isArrival = false;
    /** It is still true on another route to the same places, like how far away the route begins */
    bool isAboutTrip = false;

    bool operator==(const PromptInfo &) const = default;
};

Q_DECLARE_METATYPE(PromptInfo)
