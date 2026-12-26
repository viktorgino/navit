#pragma once

#include <map>
#include <optional>

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QString>
#include <QVersionNumber>

/** @brief The version of a file format. A higher `minor` only adds something, another `major` can't be read. */
struct FormatVersion {
    int major = 0;
    int minor = 0;
    bool operator==(const FormatVersion &) const = default;
};

/**
 * @brief Reads the fields of a JSON object that can come from anybody, and remembers the first one that is missing or
 * wrong
 *
 * Every function returns something harmless then, so it is enough to look at wrong() at the end.
 */
class JsonFields {
   public:
    /** @param place Of the object in the file, for the message */
    explicit JsonFields(const QJsonValue &value, QString place = {});

    /** The place of the first field that is wrong, empty if there is none */
    const QString &wrong() const { return m_wrong; }
    bool has(const char *name) const { return m_object.contains(QLatin1String(name)); }
    QJsonValue value(const char *name) const { return m_object.value(QLatin1String(name)); }
    QString place(const char *name) const;
    void fail(const char *name);

    /** @param pattern All of the text has to match it, `nullptr` for any text in one line */
    QString text(const char *name, qsizetype max_size, const char *pattern = nullptr);
    /** Only a whole number from `min` on, which can't be negative */
    qint64 integer(const char *name, qint64 min, qint64 max);
    /** `false` if it isn't there */
    bool flag(const char *name);
    QJsonArray list(const char *name, qsizetype max_size);
    FormatVersion version(const char *name);
    /** The one of a program, like 3.9.3 */
    QVersionNumber release(const char *name);
    /** SHA-256 or something else in hexadecimal, small letters. @param size In bytes */
    QByteArray hex(const char *name, int size);
    /** Texts by language (BCP 47). There has to be an English one. */
    std::map<QString, QString> names(const char *name);

    /** @return Nothing if there is another type, if it is empty or too long, or if it isn't just one line */
    static std::optional<QString> toText(const QJsonValue &value, qsizetype max_size);
    static QRegularExpression wholeText(const char *pattern);
    /** @brief Whether objects and lists are inside of each other more often than that. The parser of Qt has a limit of
     * its own, but it is a lot higher. */
    static bool isTooDeep(const QByteArray &json, int max_depth);

   private:
    QJsonObject m_object;
    QString m_place;
    QString m_wrong;
};

/** @return The name in the first of these languages that it has, otherwise the English one */
QString name_for(const std::map<QString, QString> &names, const QStringList &languages);
