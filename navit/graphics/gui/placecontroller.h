#pragma once

#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QString>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include "core/opening_texts.h"
#include "core/search_service.h"
#include "minutetimer.h"
#include "navitcontroller.h"

/**
 * @brief The place on the map that the user has selected, for QML
 *
 * What is known without the maps can be shown at once. The address and the details follow, they are searched in the
 * background.
 */
class PlaceController : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    /** The coordinate of the map */
    Q_PROPERTY(QPoint coordinate READ coordinate NOTIFY placeChanged)
    /** Latitude and longitude in degrees, like "48.10000, 11.50000". Empty if no place is selected. */
    Q_PROPERTY(QString position READ position NOTIFY placeChanged)
    /** Empty as long as it isn't known */
    Q_PROPERTY(QString address READ address NOTIFY addressChanged)
    /** The best description that is known now: the name of the place, its address or its position */
    Q_PROPERTY(QString label READ label NOTIFY addressChanged)
    /** What to show for the #label if more is known about the place: its name, what it is and where. All of them can be
     * empty, see place_name(), place_kind() and place_where(). */
    Q_PROPERTY(QString title READ title NOTIFY addressChanged)
    Q_PROPERTY(QString kind READ kind NOTIFY addressChanged)
    Q_PROPERTY(QString where READ where NOTIFY addressChanged)
    /** The pin that it also has in the lists and on the map, see icon_of_place(). Empty for an address. */
    Q_PROPERTY(QUrl icon READ icon NOTIFY addressChanged)
    /** It is a street whose house numbers can be shown, see NavitHousesModel */
    Q_PROPERTY(bool hasNumbers READ hasNumbers NOTIFY addressChanged)
    /** It is a street, and the maps surely have no house numbers for it. Is only known a moment later. */
    Q_PROPERTY(bool withoutNumbers READ isWithoutNumbers NOTIFY addressChanged)
    /** The maps are asked for the three texts above after the place was selected, because only its name was known. They
     * don't have to know anything. */
    Q_PROPERTY(bool describedLater READ isDescribedLater NOTIFY describedLaterChanged)
    /** From the vehicle in a straight line, like "3.4 km". Empty if nobody knows where it is. */
    Q_PROPERTY(QString distance READ distance NOTIFY distanceChanged)
    /** Whether it is open now, see opening_text(). Empty if that isn't known. */
    Q_PROPERTY(QString opening READ opening NOTIFY openingChanged)
    /** The same without the time, for where there is no space for it */
    Q_PROPERTY(QString openingBrief READ openingBrief NOTIFY openingChanged)
    /** The meaning of the #opening, for Theme.openingColor() */
    Q_PROPERTY(QString openingTone READ openingTone NOTIFY openingChanged)
    /** All of its hours, see HoursRow. Each one has the properties `kind` (like "today"), `label` and `hours`. Empty if
     * the hours are only known as a text, which is one of the #details then. */
    /** It is a car park or a charging station that is always open. The #summary is more important for these. */
    Q_PROPERTY(bool openingExpected READ isOpeningExpected NOTIFY openingChanged)
    Q_PROPERTY(QVariantList hoursTable READ hoursTable NOTIFY openingChanged)
    /** Set this to the seconds that the vehicle needs to the place, negative if that isn't known */
    Q_PROPERTY(int secondsLeft READ secondsLeft WRITE setSecondsLeft NOTIFY secondsLeftChanged)
    /** What the driver has to know about the #opening when he arrives, see arrival_text(). Usually empty. */
    Q_PROPERTY(QString arrivalNotice READ arrivalNotice NOTIFY openingChanged)
    /** The most important details in one line, see detail_summary(). Empty if there are none, or not yet. */
    Q_PROPERTY(QString summary READ summary NOTIFY detailsChanged)
    /** All of them, see DetailLine. Each one has the properties `kind` (like "phone"), `text` and `target`. The place
     * of the #hoursTable is the one with the kind "hours", there is always one if there is a table. */
    Q_PROPERTY(QVariantList details READ details NOTIFY detailsChanged)
    /** Whether there is a program for the phone numbers and the websites */
    Q_PROPERTY(bool canCall READ canCall NOTIFY programsChanged)
    Q_PROPERTY(bool canBrowse READ canBrowse NOTIFY programsChanged)
    /** Whether the address may still be found */
    Q_PROPERTY(bool searching READ isSearching NOTIFY addressChanged)

   public:
    explicit PlaceController(QObject *parent = nullptr);

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    QPoint coordinate() const { return {m_place.point.x, m_place.point.y}; }
    QString position() const { return m_position; }
    QString address() const { return m_address; }
    QString label() const;
    QString title() const;
    QString kind() const;
    QString where() const;
    QUrl icon() const;
    bool hasNumbers() const { return m_found && m_found->kind == FoundPlace::Kind::Street && m_found->has_numbers; }
    bool isWithoutNumbers() const { return m_has_no_houses; }
    bool isDescribedLater() const { return m_described_later; }
    QString distance() const { return m_distance; }
    QString summary() const { return m_summary; }
    QVariantList details() const { return m_details; }
    QString opening() const { return m_opening.text; }
    QString openingBrief() const { return m_opening.brief; }
    QString openingTone() const;
    bool isOpeningExpected() const { return m_opening_is_expected; }
    QVariantList hoursTable() const { return m_hours_table; }
    int secondsLeft() const { return m_seconds_left; }
    void setSecondsLeft(int seconds);
    QString arrivalNotice() const { return m_arrival_notice; }
    bool canCall() const { return m_can_call; }
    bool canBrowse() const { return m_can_browse; }
    /** Use this instead of asking the system */
    void setPrograms(bool can_call, bool can_browse);
    bool isSearching() const { return m_searching; }

    /**
     * @brief Select another place
     *
     * @param coordinate The one of the map
     * @param name Of the place. If it is empty the address is searched, otherwise a point of interest with this name
     * that has details.
     */
    Q_INVOKABLE void select(QPoint coordinate, const QString &name = {});
    /**
     * @brief Select a place that the map shows with a symbol or a name
     *
     * What the map knows is there at once. The index of the search has the rest, but only if it has the same place. If
     * not the address is the one of its position.
     */
    Q_INVOKABLE void selectSymbol(const MapSymbol &symbol);
    /** Tell what is known about the place that was just selected. If it is a point of interest its details are read. */
    Q_INVOKABLE void describe(const FoundPlace &place);
    /** What is known about the place, for NavitHousesModel::open() */
    Q_INVOKABLE FoundPlace found() const { return m_found.value_or(FoundPlace()); }
    /** Forget the place, its address isn't needed any more */
    Q_INVOKABLE void clear();
    /**
     * @brief Emit labelReady() as soon as the place has its final label
     *
     * What is saved with it keeps this name. If the search takes too long the label is the position.
     */
    Q_INVOKABLE void requestLabel();
    /** Put latitude and longitude into the clipboard */
    Q_INVOKABLE void copyPosition() const;
    /** Call a phone number or show a website. Nothing happens if it isn't the target of one of the #details. */
    Q_INVOKABLE void open(const QString &target) const;

   signals:
    void navitChanged();
    void placeChanged();
    void addressChanged();
    void describedLaterChanged();
    void distanceChanged();
    void detailsChanged();
    void openingChanged();
    void secondsLeftChanged();
    void programsChanged();
    void labelReady(); /**< See requestLabel(). Never comes for a place that isn't selected any more. */

   private:
    QPointer<NavitController> m_navit;
    SearchService m_service;
    MapCoord m_place;
    QString m_position, m_name, m_address;
    QString m_link_notice; /**< See link_notice() */
    bool m_searching = false;
    QTimer m_label_timer{this}; /**< Active while somebody waits for labelReady() */

    std::optional<FoundPlace> m_found; /**< What is known about the place */
    std::optional<MapSymbol> m_symbol; /**< See selectSymbol() */
    /** Its address, it isn't used before it is sure that no index has the place of the #m_symbol */
    std::optional<Address> m_symbol_address;
    bool m_symbol_is_searched = false; /**< An index may have it */
    bool m_described_later = false;
    SearchService m_details_service;
    SearchService m_houses_service;
    bool m_has_no_houses = false;
    QString m_summary;
    QVariantList m_details;
    PlaceHours m_hours;
    QString m_original_hours; /**< As in OpenStreetMap */
    OpeningText m_opening;
    bool m_opening_is_expected = false;
    QVariantList m_hours_table;
    int m_seconds_left = -1;
    QString m_arrival_notice;
    MinuteTimer m_minutes{this}; /**< Runs while the #m_hours are known */
    QString m_distance;
    QTimer m_distance_timer{this}; /**< The vehicle moves */
    bool m_can_call = false, m_can_browse = false;
    bool m_knows_programs = false; /**< See findPrograms() */
    QThreadPool m_pool;            /**< Has to be the last one, it waits for its threads */

    void updateDistance();
    void findDetails();
    void findHouses();
    void showHouses(const StreetHouses &houses);
    void setDescribedLater(bool is_later);
    void showDetails(const PlaceDetails &details);
    void updateOpening();
    void findPrograms();
    void search();
    void showAddress(const Address &address);
    void showSymbolAddress();
    void endSearch();
};
