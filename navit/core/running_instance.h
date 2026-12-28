#pragma once

#include <chrono>

#include <QLocalServer>
#include <QObject>
#include <QString>

#include "navit_core_export.h"

/**
 * @brief Lets another start of Navit give a link or the path of a file to this one
 *
 * Only programs of the same user can do that. One connection has one text with a small size, and little time for it.
 */
class NAVIT_CORE_EXPORT RunningInstance : public QObject {
    Q_OBJECT

   public:
    /** How long a connection can take */
    static constexpr std::chrono::milliseconds longest_time{3'000};

    /**
     * @brief The name of the server, another one for each configuration
     *
     * @param config_file The configuration that is used
     * @param user_folder Where the files of the user are
     */
    static QString nameFor(const QString &config_file, const QString &user_folder);

    /**
     * @brief Give a text to Navit if it runs already. Waits until it is there, but not longer than for #longest_time.
     *
     * @return `false` if Navit doesn't run, or if it doesn't answer
     */
    static bool send(const QString &name, const QString &text);

    explicit RunningInstance(QString name, QObject *parent = nullptr);

    const QString &name() const { return m_name; }
    /** @brief Wait for the texts of others. @return `false` if another Navit with the same name does that already */
    bool listen();
    /** The connections that aren't at their end, for tests */
    int connections() const { return m_connections; }

   signals:
    /** Something should be opened, nobody has checked what it is. The window should come to the front. */
    void opened(const QString &text);

   private:
    const QString m_name;
    int m_connections = 0; /**< The server closes them, so it is behind it */
    QLocalServer m_server{this};

    void serve(QLocalSocket *socket);
};
