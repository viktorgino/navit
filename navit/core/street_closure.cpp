#include "core/street_closure.h"

#include "core/shown_text.h"
#include "core/translations.h"

static QString shown_time(const QTime &time) { return time.toString(QStringLiteral("HH:mm")); }

QString StreetClosure::text() const {
    const bool isPermit = reason == Reason::Permit;
    if (!hasHours())
        return isPermit ? Translations::translate("Permit needed at certain times")
                        : Translations::translate("No through traffic at certain times");
    return (isPermit ? Translations::translate("Permit needed %1") : Translations::translate("No through traffic %1"))
        .arg(ShownText::isolated(QStringLiteral("%1\u2013%2").arg(shown_time(local_from), shown_time(local_to))));
}

QString StreetClosure::changeText(bool is_avoided) const {
    if (local_opened.isValid()) {
        const QString text = [&] {
            if (reason == Reason::Permit)
                return is_avoided ? Translations::translate("New route: permit needed until %1")
                                  : Translations::translate("Permit needed until %1, and there is no other way");
            return is_avoided ? Translations::translate("New route: no through traffic until %1")
                              : Translations::translate("No through traffic until %1, and there is no other way");
        }();
        return text.arg(shown_time(local_opened));
    }
    if (!local_from.isValid()) return {};
    const QString text = [&] {
        if (reason == Reason::Permit)
            return is_avoided ? Translations::translate("New route: permit needed from %1")
                              : Translations::translate("Permit needed from %1, and there is no other way");
        return is_avoided ? Translations::translate("New route: no through traffic from %1")
                          : Translations::translate("No through traffic from %1, and there is no other way");
    }();
    return text.arg(shown_time(local_from));
}
