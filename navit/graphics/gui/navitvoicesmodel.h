#pragma once

#include <vector>

#include <QPointer>
#include <QString>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include "core/voice_manager.h"
#include "entriesmodel.h"
#include "navitcontroller.h"

/**
 * @brief The rows of the page for voices: who can speak now, and what can be downloaded or imported
 *
 * What can be done with a row are the `actions`, for run().
 */
class NavitVoicesModel : public EntriesModel {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(NavitController *navit READ navit WRITE setNavit NOTIFY navitChanged)
    /** Whether the maker of the list can be trusted, see MapsQuestion.qml. Empty if there is nothing to ask. */
    Q_PROPERTY(QVariantMap question READ question NOTIFY questionChanged)

   public:
    using EntriesModel::EntriesModel;

    NavitController *navit() const { return m_navit; }
    void setNavit(NavitController *navit);
    /** Only for tests, setNavit() does it otherwise */
    void setManager(VoiceManager *manager);
    QVariantMap question() const { return m_question; }

    /** @param id What the `region` of the row says */
    Q_INVOKABLE void run(const QString &action, const QString &id);
    /** @return What the user should be asked before run(), in the form of the question(). Empty if nothing is lost. */
    Q_INVOKABLE QVariantMap confirmation(const QString &action, const QString &id) const;
    /** @param key Of the question(), it is ignored if there is another one now */
    Q_INVOKABLE void answer(const QString &key, bool is_accepted);

   signals:
    void navitChanged();
    void questionChanged();

   private:
    struct Problem {
        QString text, advice;
    };

    QPointer<NavitController> m_navit;
    QPointer<VoiceManager> m_manager;
    QVariantMap m_question;
    QString m_listening;                         /**< The last VoiceManager::listeningTo() */
    QString m_silent_voice, m_listening_problem; /**< Why the last sample couldn't be heard */

    void update(bool is_toggled) override;
    void updateVoice(const QString &id);
    std::vector<Row> makeRows() const;
    void addState(std::vector<Row> &rows) const;
    void addOffers(std::vector<Row> &rows, const std::vector<NaturalVoice> &voices) const;
    void addList(std::vector<Row> &rows) const;
    void addFound(std::vector<Row> &rows) const;
    Row systemRow() const;
    Row speedRow() const;
    Row voiceRow(const NaturalVoice &voice) const;
    void describe(Row &row, const NaturalVoice &voice) const;
    QVariantMap findQuestion() const;
    static Problem describe(const MapProblem &problem);
};
