#pragma once

#include <chrono>
#include <memory>
#include <optional>
#include <vector>

#include <QString>

#include "core/lane_guidance.h"
#include "core/maneuver.h"
#include "navit_core_export.h"

class PromptParts;
struct DriverAlert;

/** A piece of a prompt */
struct PromptPiece {
    QString text;
    bool fixed = true; /**< One of a limited number of texts, so it can be kept as audio. Names of roads aren't. */

    bool operator==(const PromptPiece &) const = default;
};

/** Something the voice says */
struct Prompt {
    std::vector<PromptPiece> pieces; /**< In the order they are spoken, with the spaces between them */

    QString text() const;
    bool operator==(const Prompt &) const = default;
};

/**
 * @brief Makes the instructions for the driver, the ones the voice says and the ones that are shown
 *
 * There is a complete sentence for each situation, because other languages need another order, other cases or other
 * articles than English. They are in the catalogues in po/ like all texts. What is put into them has only one place in
 * the sentence, so a translator knows which form it needs: a distance after "in", a distance from a place, or an exit.
 *
 * A prompt never mixes two languages. A language that doesn't have all of the sentences uses the ones of the old
 * Navit, see PromptParts. If it doesn't have these either, everything is in English.
 *
 * The voice gets the units as words, distances without decimals, only one name of a road and no abbreviations. A road
 * number is written in one word ("A9"), voices then read the letter as a letter and not as the word "a". They know the
 * numbers of their language, so it only looks different where people say it in another way than the voice would:
 * "A4 2 3 2" for the A4232 in English, and "M7-es" for the M7 in Hungarian. That is also so if the number is a part of
 * a name or of the text of a sign, like "A4067 Pontardawe".
 *
 * Two maneuvers that follow in quick succession are two sentences in one prompt: "Turn left onto High Street. Then
 * immediately turn right." The second one is a complete sentence, too. This way there is only one more for each kind of
 * maneuver and not one for each combination, and no language has to connect two sentences that were made for
 * themselves.
 *
 * An exit with a number is told with it, and where it leads to is what is on the sign: "Take the exit on the left,
 * junction 32, towards Cardiff". The lanes are a sentence of their own, too: "Use the two right lanes". The same goes
 * for alerts, like "Level crossing in 300 meters". A language that has no translation of these sentences does without
 * them.
 */
class NAVIT_CORE_EXPORT PromptBuilder {
   public:
    enum class Source {
        Sentences,    /**< Complete sentences in the language of the user */
        OldSentences, /**< Sentences of the old Navit in the language of the user */
        English,      /**< Complete sentences in English */
    };

    /** The driver is told if the street is farther away from the place than this, in meters */
    static constexpr int farFromStreet = 100;
    /** Whether that is so, otherwise the driver would look for the place beside the street */
    static bool isAway(const RouteManeuver &maneuver);

    /** For the language that is loaded now, see Translations. It is the same one until the end. */
    PromptBuilder();
    ~PromptBuilder();

    Source source() const { return m_source; }
    /** Of the prompts, like "de". It is "en" if there are none in the language of the user. */
    QString language() const { return m_language; }

    /**
     * @brief What the voice says about a maneuver
     *
     * @param distance To the maneuver in meters, 0 if it has to be done now
     * @param second What has to be done right after it, `nullptr` if there is time for another prompt. Is left out if
     * it can't follow, see canFollow().
     * @return Nothing if there is nothing to do
     */
    Prompt spoken(
        const RouteManeuver &maneuver, int distance, bool imperial, const RouteManeuver *second = nullptr) const;
    /** Whether the language has a sentence for a maneuver after another one. The old ones don't have it. */
    bool canFollow(const RouteManeuver &maneuver) const;
    /**
     * @brief Tell the driver which lanes are right
     *
     * @param distance To the junction in meters, if the driver only passes it: "In 500 meters, keep in the two right
     * lanes". 0 for the sentence that follows the one for a maneuver, see withLanes().
     * @return Nothing if the lanes have no name that is easy to understand, or if the language has no sentence for them
     */
    Prompt spokenLanes(const Lanes &lanes, int distance, bool imperial) const;
    /** Add the lanes to the prompt for the maneuver there. Nothing if they can't be told. */
    Prompt withLanes(Prompt prompt, const Lanes &lanes) const;
    /** Estimate how long the voice needs for a text. It isn't known, because it depends on the voice. */
    static std::chrono::milliseconds duration(const QString &text);
    /** @return Nothing if the driver should only see the alert, or if the language has no sentences for them */
    Prompt spokenAlert(const DriverAlert &alert, bool imperial) const;
    /** What the voice says if the route begins somewhere else */
    Prompt spokenBeginning(int distance, bool imperial) const;

    /** The same as spoken(), but for reading */
    QString shown(const RouteManeuver &maneuver, int distance, bool imperial) const;
    /** Like "Turn left", without the road and the distance */
    QString shownAction(const RouteManeuver &maneuver, bool imperial) const;
    /** Like "500 m" or "1.5 km" */
    static QString shownDistance(int meters, bool imperial);

   private:
    Source m_source = Source::English;
    QString m_language;
    std::unique_ptr<const PromptParts> m_parts; /**< Only for the old sentences */

    QString translate(const char *text) const;
    QString translate(const char *singular, const char *plural, int number) const;
    QString spokenDistance(int meters, bool imperial, bool afterIn) const;
    QString exitText(int number) const;
    bool hasText(const char *text) const;
    QString spokenNumber(const QString &road) const;
    QString spokenName(const QString &name) const;
    QString spokenSign(const QString &places) const;
    QString spokenRoad(const RouteManeuver &maneuver) const;
    std::optional<Prompt> spokenExit(const RouteManeuver &maneuver, int distance, bool imperial) const;
    Prompt sentence(const RouteManeuver &maneuver, int distance, bool imperial, bool isSpoken, bool withRoad) const;
};
