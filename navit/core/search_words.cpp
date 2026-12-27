#include "core/search_words.h"

#include <algorithm>
#include <utility>

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include "core/logging.h"
#include "core/text_normaliser.h"
#include "runtime_paths.h"

namespace {

/** Larger files are not from us */
constexpr qint64 max_file_size = 1'000'000;

constexpr QLatin1StringView english("en");

/** Real words have fewer ways to write them. More of them would only make the search slow. */
constexpr std::size_t max_spellings = 16;

QString normalised(const QString &phrase) { return normalised_words(phrase).join(QLatin1Char(' ')); }

/** @brief One of the files. What is wrong in it is collected, and logged when it is destroyed. */
class WordFile {
   public:
    /** @param path An empty object is read if there is no such file */
    explicit WordFile(const QString &path) : m_path(path) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            m_problems += file.errorString();
            return;
        }
        QJsonParseError error;
        const QJsonDocument document = QJsonDocument::fromJson(file.read(max_file_size), &error);
        if (error.error != QJsonParseError::NoError)
            m_problems += QStringLiteral("%1 at character %2").arg(error.errorString()).arg(error.offset);
        else if (!document.isObject())
            m_problems += QStringLiteral("it is not an object");
        m_object = document.object();
    }
    ~WordFile() {
        if (m_problems.isEmpty()) return;
        /* the first ones are enough to find the fault */
        qCWarning(
            lcSearch, "some words for the search can't be used, %s: %s", qUtf8Printable(m_path),
            qUtf8Printable(m_problems.first(std::min<qsizetype>(m_problems.size(), 5)).join(QStringLiteral(", "))));
    }
    WordFile(const WordFile &) = delete;
    WordFile &operator=(const WordFile &) = delete;

    void addProblem(const QString &problem) { m_problems += problem; }

    QJsonArray list(const char *name) { return toList(m_object.value(QLatin1String(name)), QLatin1String(name)); }
    QJsonObject object(const char *name) {
        const QJsonValue value = m_object.value(QLatin1String(name));
        if (!value.isObject() && !value.isUndefined()) addProblem(QLatin1String(name));
        return value.toObject();
    }

    /** @return The phrases of a list, normalised */
    QStringList phrases(const QJsonValue &value, const QString &name) {
        QStringList ret;
        for (const QJsonValue &element : toList(value, name)) {
            const QString phrase = normalised(element.toString());
            if (phrase.isEmpty())
                addProblem(name);
            else
                ret += phrase;
        }
        return ret;
    }
    void addPhrases(QSet<QString> &target, const char *name) {
        for (const QString &phrase : phrases(m_object.value(QLatin1String(name)), QLatin1String(name)))
            target += phrase;
    }

    /** @return Pairs of single words, normalised */
    std::vector<std::pair<QString, QString>> pairs(const char *name) {
        std::vector<std::pair<QString, QString>> ret;
        const QJsonObject object = this->object(name);
        for (auto i = object.begin(); i != object.end(); ++i) {
            const QStringList from = normalised_words(i.key()), to = normalised_words(i.value().toString());
            if (from.size() == 1 && to.size() == 1)
                ret.emplace_back(from.first(), to.first());
            else
                addProblem(i.key());
        }
        return ret;
    }

   private:
    QString m_path;
    QJsonObject m_object;
    QStringList m_problems;

    QJsonArray toList(const QJsonValue &value, const QString &name) {
        if (!value.isArray() && !value.isUndefined()) addProblem(name);
        return value.toArray();
    }
};

void addWord(QHash<QString, QStringList> &words, const QString &from, const QString &to) {
    QStringList &list = words[from];
    if (from != to && !list.contains(to)) list += to;
}

QRegularExpression pattern(const QString &text) {
    return QRegularExpression(text, QRegularExpression::CaseInsensitiveOption);
}

void readCategories(SearchWords &words, WordFile &file) {
    for (const QJsonValue &value : file.list("categories")) {
        SearchCategory category;
        category.id = value[QLatin1String("id")].toString();
        for (const QJsonValue &tag : value[QLatin1String("tags")].toArray()) {
            if (tag.toString().contains(QLatin1Char('=')))
                category.tags += tag.toString();
            else
                file.addProblem(category.id);
        }
        category.open_first = value[QLatin1String("open_first")].toBool();
        for (const QJsonValue &name : value[QLatin1String("items")].toArray()) {
            const ItemType type = ItemType::fromName(name.toString().toStdString());
            if (type != type_none)
                category.items.push_back(type);
            else
                file.addProblem(name.toString());
        }
        if (category.id.isEmpty() || category.tags.isEmpty() || words.category(category.id))
            file.addProblem(QStringLiteral("categories"));
        else
            words.categories.push_back(std::move(category));
    }
}

void readPostcodes(SearchWords &words, WordFile &file, const QStringList &countries) {
    const QJsonObject postcodes = file.object("postcodes");
    for (const QString &country : countries) {
        const QString code = country.toUpper();
        const QJsonValue value = postcodes.value(code);
        if (value.isUndefined() ||
            std::ranges::find(words.postcodes, code, &PostcodePattern::country) != words.postcodes.end())
            continue;
        const QString whole = value[QLatin1String("whole")].toString(), part = value[QLatin1String("part")].toString();
        PostcodePattern postcode{
            .country = code,
            /* not in the middle of a word */
            .whole = pattern(QStringLiteral("(?<!\\w)(?:%1)(?!\\w)").arg(whole)),
            /* "(?!)" never matches */
            .part = pattern(QRegularExpression::anchoredPattern(part.isEmpty() ? QStringLiteral("(?!)") : part)),
            .rest = value[QLatin1String("rest")].toInt()};
        if (whole.isEmpty() || !postcode.whole.isValid() || !postcode.part.isValid()) {
            file.addProblem(code);
            continue;
        }
        words.postcodes.push_back(std::move(postcode));
    }
}

void readLanguage(SearchWords &words, WordFile &file) {
    const QJsonObject abbreviations = file.object("abbreviations");
    for (auto i = abbreviations.begin(); i != abbreviations.end(); ++i) {
        const QString abbreviation = normalised(i.key());
        if (abbreviation.isEmpty()) {
            file.addProblem(i.key());
            continue;
        }
        for (const QString &word : file.phrases(i.value(), i.key())) {
            addWord(words.abbreviations, abbreviation, word);
            addWord(words.abbreviations, word, abbreviation);
        }
    }
    std::ranges::move(file.pairs("endings"), std::back_inserter(words.endings));
    std::ranges::move(file.pairs("letters"), std::back_inserter(words.letters));

    file.addPhrases(words.small_words, "small_words");
    file.addPhrases(words.near, "near");
    file.addPhrases(words.near_me, "near_me");
    file.addPhrases(words.open_now, "open_now");
    file.addPhrases(words.always_open, "always_open");
    file.addPhrases(words.streets, "streets");
    file.addPhrases(words.units, "units");

    const QJsonObject countries = file.object("countries");
    for (auto i = countries.begin(); i != countries.end(); ++i)
        words.country_names[i.key().toUpper()] += file.phrases(i.value(), i.key());

    const QJsonObject categories = file.object("categories");
    /* there is a message already if there are none at all */
    if (words.categories.empty()) return;
    /* the most useful category is the first one if a phrase has several */
    for (const SearchCategory &category : words.categories) {
        for (const QString &phrase : file.phrases(categories.value(category.id), category.id))
            words.addCategoryPhrase(category.id, phrase);
    }
    for (const QString &id : categories.keys()) {
        if (!words.category(id)) file.addProblem(id);
    }
}

/**
 * @brief Replace letters, each one of them or not: the first "ue" of "neuenbuerg" is a real one, the second one is "ü"
 *
 * @return The word itself is the first one
 */
QStringList spellings(const QString &word, const std::vector<std::pair<QString, QString>> &letters) {
    QStringList ret = {QString()};
    for (qsizetype i = 0; i < word.size();) {
        const QStringView rest = QStringView(word).sliced(i);
        const auto found =
            std::ranges::find_if(letters, [&](const auto &letter) { return rest.startsWith(letter.first); });
        if (found == letters.end()) {
            for (QString &spelling : ret) spelling += word[i];
            i++;
            continue;
        }
        const auto &[from, to] = *found;
        const qsizetype count = ret.size();
        const bool both = 2 * static_cast<std::size_t>(count) <= max_spellings;
        for (qsizetype n = 0; n < count; n++) {
            if (both) ret += ret[n] + to;
            ret[n] += from;
        }
        i += from.size();
    }
    return ret;
}

/** @return The language without country and script, empty if it isn't one. It can come from the file of a map. */
QString baseLanguage(const QString &language) {
    static const QRegularExpression expression(QStringLiteral("^([a-z]{2,3})(?:[-_.@].*)?$"));
    return expression.match(language).captured(1);
}

}  // namespace

SearchWords SearchWords::load(const QStringList &languages, const QStringList &countries, const QString &folder) {
    const auto pathOf = [&](const QString &name) {
        const QString file = name + QStringLiteral(".json");
        return folder.isEmpty() ? NavitPaths::resolveConfigFile(QStringLiteral("search/") + file)
                                : folder + QLatin1Char('/') + file;
    };
    SearchWords ret;
    ret.first_language = baseLanguage(languages.value(0));
    {
        WordFile file(pathOf(QStringLiteral("common")));
        readCategories(ret, file);
        readPostcodes(ret, file, countries);
    }
    for (const QString &name : languages + QStringList{QString(english)}) {
        const QString language = baseLanguage(name);
        if (language.isEmpty() || ret.languages.contains(language)) continue;
        const QString path = pathOf(language);
        if (language != english && !QFileInfo::exists(path)) continue;
        WordFile file(path);
        readLanguage(ret, file);
        ret.languages += language;
    }
    return ret;
}

void SearchWords::addCategoryPhrase(const QString &id, const QString &phrase) {
    const QString words = normalised(phrase);
    if (words.isEmpty() || !category(id)) return;
    QStringList &ids = category_phrases[words];
    if (!ids.contains(id)) ids += id;
}

const SearchCategory *SearchWords::category(const QString &id) const {
    const auto found = std::ranges::find(categories, id, &SearchCategory::id);
    return found != categories.end() ? &*found : nullptr;
}

QStringList SearchWords::tagsOf(ItemType type) const {
    const SearchCategory *ret = nullptr;
    for (const SearchCategory &category : categories) {
        if (std::ranges::find(category.items, type) == category.items.end()) continue;
        if (!ret || category.items.size() < ret->items.size()) ret = &category;
    }
    return ret ? ret->tags : QStringList();
}

std::vector<PlaceIndex::Word> SearchWords::alternatives(const QString &word, bool open) const {
    std::vector<PlaceIndex::Word> ret;
    const auto add = [&ret](const QString &text, bool is_open = false) {
        const auto found = std::ranges::find(ret, text, &PlaceIndex::Word::text);
        if (found == ret.end())
            ret.push_back({text, is_open});
        else if (is_open)
            found->open = true;
    };
    add(word, open);
    for (const QString &other : abbreviations.value(word)) add(other);
    for (const auto &[from, to] : endings) {
        for (const auto &[ending, other] : {std::pair(from, to), std::pair(to, from)}) {
            if (word.size() > ending.size() && word.endsWith(ending)) add(word.chopped(ending.size()) + other);
        }
    }
    for (const PlaceIndex::Word &other : std::vector(ret)) {
        for (const QString &spelling : spellings(other.text, letters)) add(spelling, other.open);
    }
    return ret;
}
