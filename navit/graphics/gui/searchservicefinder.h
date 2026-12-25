#pragma once

#include <utility>

#include "core/search_service.h"
#include "resultsfinder.h"

/** @brief The search in the maps that have an index of all names */
class SearchServiceFinder : public ResultsFinder {
    Q_OBJECT

   public:
    explicit SearchServiceFinder(QObject *parent = nullptr) : ResultsFinder(parent) {
        connect(&m_service, &SearchService::placesFound, this, [this](const PlaceResults &results) {
            emit found(m_number, results);
        });
    }

    void search(int number, std::vector<Map> maps, TextRequest request) override {
        m_number = number;
        m_service.searchText(std::move(maps), std::move(request));
    }
    void prepare(std::vector<Map> maps) override { m_service.prepareText(std::move(maps)); }
    void cancel() override { m_service.cancel(); }
    void release() override { m_service.releaseText(); }

   private:
    SearchService m_service;
    int m_number = 0;
};
