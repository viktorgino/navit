#pragma once

#include <QSettings>
#include <QString>
#include <QStringList>

#include "navit_core_export.h"

/**
 * @brief Tells Windows that Navit can open links to places and files with tracks
 *
 * Only for the current user, and only if he wants it. Another program that opens these links already is never replaced,
 * and the files are only offered to open them with Navit. Other systems find that in the desktop file instead.
 */
class NAVIT_CORE_EXPORT LinkRegistration {
   public:
    /** The only place where something is written, see QSettings::NativeFormat */
    static constexpr char registry[] = R"(HKEY_CURRENT_USER\Software\Classes)";

    /**
     * @param classes Usually the #registry, a file for tests
     * @param program The path of Navit
     */
    LinkRegistration(QSettings &classes, const QString &program);

    /** @return What was done, a sentence per line */
    QStringList add();
    /** @brief Take back what add() has done, and nothing else. @return What was done */
    QStringList remove();

   private:
    QSettings &m_classes;
    const QString m_command;

    bool opensLinks() const;
    QString result(const QString &done);
};
