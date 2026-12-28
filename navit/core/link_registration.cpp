#include "core/link_registration.h"

#include <QDir>

#include "core/translations.h"

namespace {

/* The name "." is the value without a name of a key, see QSettings */
constexpr QLatin1String link_command{"geo/shell/open/command/."};
/* Navit's own value: what it has written as the command. It can be another folder now, so the path doesn't tell it. */
constexpr QLatin1String link_mark{"geo/Navit"};
constexpr QLatin1String file_type{"navit.track"};
constexpr QLatin1String suffixes[] = {QLatin1String(".gpx"), QLatin1String(".kml"), QLatin1String(".kmz")};

QString offer(QLatin1String suffix) { return suffix + QLatin1String("/OpenWithProgids/") + file_type; }

}  // namespace

LinkRegistration::LinkRegistration(QSettings &classes, const QString &program, const QSettings *all_users)
    : m_classes(classes),
      m_all_users(all_users),
      m_command('"' + QDir::toNativeSeparators(program) + QStringLiteral("\" \"%1\"")) {}

bool LinkRegistration::opensLinks() const {
    const QString command = m_classes.value(link_command).toString();
    /* another program may have replaced the command later, the mark is still there then */
    return !command.isEmpty() &&
           (command.compare(m_command, Qt::CaseInsensitive) == 0 || command == m_classes.value(link_mark).toString());
}

bool LinkRegistration::isFree() const {
    return m_classes.value(link_command).toString().isEmpty() &&
           (!m_all_users || m_all_users->value(link_command).toString().isEmpty());
}

QString LinkRegistration::result(const QString &done) {
    m_classes.sync();
    if (m_classes.status() == QSettings::NoError) return done;
    return Translations::translate("The settings of Windows couldn't be changed.");
}

QStringList LinkRegistration::add() {
    QStringList ret;
    if (opensLinks() || isFree()) {
        m_classes.setValue("geo/.", "URL:geo");
        m_classes.setValue("geo/URL Protocol", "");
        m_classes.setValue(link_command, m_command);
        m_classes.setValue(link_mark, m_command);
        ret += result(Translations::translate("Navit opens links to places (geo:) now."));
    }
    else {
        ret += Translations::translate("Another program opens links to places (geo:), that wasn't changed.");
    }
    m_classes.setValue(file_type + QLatin1String("/."), Translations::translate("Places and tracks"));
    m_classes.setValue(file_type + QLatin1String("/shell/open/command/."), m_command);
    for (const QLatin1String suffix : suffixes) m_classes.setValue(offer(suffix), "");
    ret += result(Translations::translate("Navit is offered to open GPX, KML and KMZ files now."));
    ret += Translations::translate("Only the settings of this user were changed: %1").arg(QLatin1String(registry));
    return ret;
}

QStringList LinkRegistration::remove() {
    QStringList ret;
    if (opensLinks()) {
        m_classes.remove("geo");
        ret += result(Translations::translate("Navit doesn't open links to places (geo:) any more."));
    }
    else {
        m_classes.remove(link_mark);
    }
    if (m_classes.contains(file_type + QLatin1String("/shell/open/command/."))) {
        m_classes.remove(file_type);
        for (const QLatin1String suffix : suffixes) m_classes.remove(offer(suffix));
        ret += result(Translations::translate("Navit isn't offered to open GPX, KML and KMZ files any more."));
    }
    if (ret.isEmpty()) ret += Translations::translate("Navit wasn't registered for links or files.");
    return ret;
}
