#pragma once

#include <optional>
#include <vector>

#include <QString>
#include <QStringList>
#include <QStringView>

#include "core/geo_coord.h"
#include "core/place_finder.h"
#include "core/query_parser.h"

/**
 * @brief Looks for a shop and the street where it is, for find_places()
 *
 * An index has the shops only with their town, so nothing has the words of both.
 */
class ShopSearch {
   public:
    /** @param finder Has to exist as long as this */
    explicit ShopSearch(PlaceFinder &finder) : m_finder(finder) {}

    struct Found {
        Candidates places;
        /** The part of the text that the #places are for. Empty if that is all of it. */
        QString address = {};
        /** The words where the shops are, if that they are really there is only assumed */
        QStringList left_out = {};
    };
    /** @brief "Costa, 53 High Street, Porthmadog", or the name of a house before its address */
    std::optional<Found> behindName(QStringView text);
    /** @brief "tesco extra western avenue". Both have to be called like that, otherwise there would nearly always be
     * something. */
    std::optional<Found> whatAndWhere(const QueryReading &reading, const QueryWords &all);

   private:
    PlaceFinder &m_finder;

    /**
     * @brief Look for a shop at one of some streets or houses, the best ones are the first
     *
     * @return The ones that have the first of these addresses that any has. Otherwise the ones that are only close to
     * one of them.
     */
    Candidates shopsAt(const Candidates &places, const QueryWords &shop);
    /** @return Only if the map knows that they are in one of the streets */
    Candidates shopsIn(const Candidates &streets, const QueryWords &name);
    /** Whether a shop is in a house or a street, as far as the map knows. It has to be close to it already. */
    bool isAt(const Candidate &shop, const Candidate &place) const;
    std::optional<Found> atStreet(const QueryReading &reading, const QueryWords &what, const QueryWords &where);

    /** @return The houses or streets that are really meant by an address, the best ones first */
    Candidates streetsOf(const QueryReading &reading);
    Candidates streetsWith(const QueryReading &reading, const NameMatcher &matcher, double min);
};
