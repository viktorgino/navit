#include "core/translations.h"

#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>

#include <QCoreApplication>
#include <QDir>
#include <QLocale>
#include <QReadLocker>
#include <QReadWriteLock>
#include <QRegularExpression>
#include <QTranslator>

#include "core/logging.h"
#include "navit_nls.h"

namespace {

/** The catalogues don't have contexts, Qt's functions look for a text in the one of the class or the QML file */
class CatalogTranslator : public QTranslator {
   public:
    QString translate(const char *context, const char *text, const char *disambiguation, int number) const override {
        const QString ret = QTranslator::translate(context, text, disambiguation, number);
        return ret.isNull() ? QTranslator::translate("", text, nullptr, number) : ret;
    }
};

std::unique_ptr<CatalogTranslator> translator;
QReadWriteLock translator_lock;

QString find(const char *text, int number) {
    QReadLocker lock(&translator_lock);
    return translator && *text ? translator->translate("", text, nullptr, number) : QString();
}

/** The C code expects that the texts are never freed. There is a limited number of them */
const char *keep(const QString &text) {
    static std::mutex mutex;
    static std::unordered_set<std::string> texts;
    std::lock_guard lock(mutex);
    return texts.insert(text.toStdString()).first->c_str();
}

QStringList folders() {
    QStringList ret;
    if (const QString folder = qEnvironmentVariable("NAVIT_LOCALEDIR"); !folder.isEmpty()) ret.append(folder);
    if (QCoreApplication::instance()) {
        const QString application = QCoreApplication::applicationDirPath();
        for (const char *folder : {"/locale", "/../locale", "/../" SHARE_DIR "/locale"})
            ret.append(application + QLatin1String(folder));
    }
    return ret;
}

}  // namespace

QStringList Translations::languages() {
    static const QRegularExpression encoding(QStringLiteral("[.@].*"));
    for (const char *variable : {"LC_ALL", "LC_MESSAGES", "LANG"})
        if (const QString name = qEnvironmentVariable(variable).remove(encoding); !name.isEmpty())
            return {name == QLatin1String("POSIX") ? QStringLiteral("C") : name};
    return QLocale::system().uiLanguages(QLocale::TagSeparator::Underscore);
}

bool Translations::load(const QString &language, const QString &folder) {
    auto loaded = std::make_unique<CatalogTranslator>();
    bool found = false;
    if (language != QLatin1String("C")) {
        for (const QString &path : folder.isEmpty() ? folders() : QStringList{folder}) {
            found = loaded->load(QStringLiteral("navit_") + language, path);
            if (found) break;
        }
    }
    qCInfo(lcCore) << "Translations for" << language << (found ? loaded->filePath() : QStringLiteral("not found"));

    if (translator && QCoreApplication::instance()) QCoreApplication::removeTranslator(translator.get());
    {
        QWriteLocker lock(&translator_lock);
        translator = found ? std::move(loaded) : nullptr;
    }
    if (translator && QCoreApplication::instance()) QCoreApplication::installTranslator(translator.get());
    return found;
}

QString Translations::translate(const char *text) {
    const QString ret = find(text, -1);
    return ret.isEmpty() ? QString::fromUtf8(text) : ret;
}

QString Translations::translate(const char *singular, const char *plural, int number) {
    const QString ret = find(singular, number);
    return ret.isEmpty() ? QString::fromUtf8(number == 1 ? singular : plural) : ret;
}

const char *navit_nls_gettext(const char *msgid) {
    const QString text = find(msgid, -1);
    return text.isEmpty() ? msgid : keep(text);
}

const char *navit_nls_ngettext(const char *msgid, const char *msgid_plural, unsigned long int n) {
    const QString text = find(msgid, int(n % 1000000));
    return text.isEmpty() ? (n == 1 ? msgid : msgid_plural) : keep(text);
}

const char *navit_nls_country(void) {
    const QStringList languages = Translations::languages();
    const QLocale locale(languages.isEmpty() ? QStringLiteral("C") : languages.first());
    /* QLocale would guess the most likely country otherwise */
    if (locale.language() == QLocale::C || !languages.first().contains(QLatin1Char('_'))) return nullptr;
    const QString code = QLocale::territoryToCode(locale.territory());
    return code.size() == 2 ? keep(code) : nullptr;
}

void navit_nls_main_init(void) {
    for (const QString &language : Translations::languages())
        if (Translations::load(language) || language == QLatin1String("en")) return;
}
