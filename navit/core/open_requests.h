#pragma once

#include <deque>
#include <optional>

#include <QObject>
#include <QString>

#include "navit_core_export.h"

/**
 * @brief What Navit was asked to open from outside: with the command line, by another start of it or by the system
 *
 * It waits here until the user interface is there. Nothing in it can be trusted. Only for the thread of the user
 * interface.
 */
class NAVIT_CORE_EXPORT OpenRequests : public QObject {
    Q_OBJECT

   public:
    /** Longer ones are ignored, the text of a chat with a link in it is shorter */
    static constexpr qsizetype max_length = 8192;
    /** More of them don't wait, nobody opens so many by hand */
    static constexpr std::size_t max_waiting = 4;

    using QObject::QObject;

    /** @brief An argument of the program in a form that another program can use, too: the whole path of a file */
    static QString fromArgument(const QString &argument);

    /** @brief The path of a file with places or tracks that the text names, whether it exists or not. Empty if it is
     * something else, like a link to a map. Only files on this computer. */
    static QString pathOfFile(const QString &text);

    /** @brief Whether a text names a file in a folder that another computer shares. Windows would ask that one with the
     * name of the user, so a link must not do that. The file has to be copied first. */
    static bool isOnAnotherComputer(const QString &text);

    /** @return Whether it will be opened */
    bool add(const QString &text);
    /** @brief The one that waits the longest, nothing if there is none */
    std::optional<QString> take();

   signals:
    void added();

   private:
    std::deque<QString> m_waiting;
};
