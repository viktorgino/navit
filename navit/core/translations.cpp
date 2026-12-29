#include "core/translations.h"

#include <atomic>
#include <memory>

#include <QCoreApplication>
#include <QDir>
#include <QLocale>
#include <QReadLocker>
#include <QReadWriteLock>
#include <QRegularExpression>
#include <QTranslator>

#include "core/logging.h"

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
std::atomic<bool> is_right_to_left = false;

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
    // TRANSLATORS: "RTL" if your language is written from right to left, "LTR" or nothing otherwise. It isn't shown.
    is_right_to_left = translate("QT_LAYOUT_DIRECTION") == QLatin1String("RTL");
    if (translator && QCoreApplication::instance()) QCoreApplication::installTranslator(translator.get());
    return found;
}

QString Translations::language() {
    QReadLocker lock(&translator_lock);
    return translator ? translator->language() : QString();
}

QString Translations::languageOfUser() {
    const QString loaded = language();
    if (loaded.isEmpty()) return loaded;
    const QString plain = loaded.section(QLatin1Char('_'), 0, 0);
    for (const QString &name : languages()) {
        /* Windows also has names like "fr_Latn_CA" */
        const QStringList parts = name.split(QLatin1Char('_'));
        if (parts.size() > 1 && parts.first() == plain && parts.last().size() == 2)
            return plain + QLatin1Char('_') + parts.last();
    }
    return loaded;
}

bool Translations::isRightToLeft() { return is_right_to_left; }

QString Translations::find(const char *text, int number) {
    QReadLocker lock(&translator_lock);
    return translator && *text ? translator->translate("", text, nullptr, number) : QString();
}

QString Translations::translate(const char *text) {
    const QString ret = find(text);
    return ret.isEmpty() ? QString::fromUtf8(text) : ret;
}

QString Translations::translate(const char *singular, const char *plural, int number) {
    const QString ret = find(singular, number);
    return ret.isEmpty() ? QString::fromUtf8(number == 1 ? singular : plural) : ret;
}

void Translations::loadForUser() {
    for (const QString &language : languages())
        if (load(language) || language == QLatin1String("en")) return;
}

QString Translations::country() {
    const QStringList languages = Translations::languages();
    const QLocale locale(languages.isEmpty() ? QStringLiteral("C") : languages.first());
    /* QLocale would guess the most likely country otherwise */
    if (locale.language() == QLocale::C || !languages.first().contains(QLatin1Char('_'))) return {};
    const QString code = QLocale::territoryToCode(locale.territory());
    return code.size() == 2 ? code : QString();
}
