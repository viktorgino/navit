#include "core/logging.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <shared_mutex>
#include <string_view>
#include <unordered_map>
#include <utility>

#include <QDir>
#include <QFile>
#include <QStringList>

#include "core/crash_handler.h"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

Q_LOGGING_CATEGORY(lcCore, "navit.core", QtWarningMsg)
Q_LOGGING_CATEGORY(lcGraphics, "navit.graphics", QtWarningMsg)
Q_LOGGING_CATEGORY(lcGui, "navit.gui", QtWarningMsg)
Q_LOGGING_CATEGORY(lcMap, "navit.map", QtWarningMsg)
Q_LOGGING_CATEGORY(lcVehicle, "navit.vehicle", QtWarningMsg)
Q_LOGGING_CATEGORY(lcTrack, "navit.track", QtWarningMsg)
Q_LOGGING_CATEGORY(lcRoute, "navit.route", QtWarningMsg)
Q_LOGGING_CATEGORY(lcNavigation, "navit.navigation", QtWarningMsg)
Q_LOGGING_CATEGORY(lcSearch, "navit.search", QtWarningMsg)
Q_LOGGING_CATEGORY(lcTraffic, "navit.traffic", QtWarningMsg)
Q_LOGGING_CATEGORY(lcConfig, "navit.config", QtWarningMsg)
Q_LOGGING_CATEGORY(lcProfile, "navit.profile", QtWarningMsg)

dbg_level max_debug_level = lvl_warning;

namespace {
using CategoryFunction = const QLoggingCategory &(*)();

constexpr std::array categories = {lcCore,  lcGraphics,   lcGui,    lcMap,     lcVehicle, lcTrack,
                                   lcRoute, lcNavigation, lcSearch, lcTraffic, lcConfig,  lcProfile};

struct SourceName {
    std::string_view name;
    CategoryFunction category;
};

/* Beginnings of paths below the source directory, the first one that matches is used */
constexpr SourceName sources[] = {
    {"graphics/gui/", lcGui},
    {"gui/", lcGui},
    {"graphics", lcGraphics},
    {"renderer3d/", lcGraphics},
    {"map/", lcMap},
    {"map.", lcMap},
    {"maps.", lcMap},
    {"mapset", lcMap},
    {"maptype", lcMap},
    {"maptool", lcMap},
    {"file.", lcMap},
    {"cache.", lcMap},
    {"vehicle", lcVehicle},
    {"track.", lcTrack},
    {"route.", lcRoute},
    {"navigation.", lcNavigation},
    {"announcement", lcNavigation},
    {"speech", lcNavigation},
    {"search", lcSearch},
    {"country", lcSearch},
    {"linguistics", lcSearch},
    {"traffic", lcTraffic},
    {"config", lcConfig},
    {"xmlconfig", lcConfig},
    {"plugin", lcConfig},
    {"runtime_paths", lcConfig},
};

const QLoggingCategory &find_category(std::string_view path) {
    /* the part below the last directory that is called navit, the ones above can have any name */
    std::string_view name = path;
    for (size_t i = 0; i + 1 < path.size(); i++) {
        constexpr std::string_view directory = "navit";
        const bool separator = path[i] == '/' || path[i] == '\\';
        if (separator && i >= directory.size() && path.substr(i - directory.size(), directory.size()) == directory)
            name = path.substr(i + 1);
    }
    const auto same = [](char a, char b) { return a == b || (a == '/' && b == '\\'); };
    for (const SourceName &source : sources) {
        if (name.size() >= source.name.size() && std::equal(source.name.begin(), source.name.end(), name.begin(), same))
            return source.category();
    }
    return lcCore();
}

/** Get the pattern of a name in the configuration, empty if it is unknown */
QString category_pattern(const QString &name) {
    if (name.contains('.') || name.contains('*')) return name;
    if (name == "global" || name == "navit") return QStringLiteral("navit.*");
    const QString category = "navit." + name.section('_', 0, 0);
    const bool known = std::ranges::any_of(
        categories, [&](CategoryFunction function) { return category == QLatin1String(function().categoryName()); });
    return known ? category : QString();
}

/** @brief A file descriptor that is closed when it isn't needed any more */
class UniqueFd {
   public:
    explicit UniqueFd(int fd = -1) : m_fd(fd) {}
    UniqueFd(const UniqueFd &) = delete;
    UniqueFd &operator=(const UniqueFd &) = delete;
    UniqueFd(UniqueFd &&other) noexcept : m_fd(other.release()) {}
    UniqueFd &operator=(UniqueFd &&other) noexcept {
        std::swap(m_fd, other.m_fd);
        return *this;
    }
    ~UniqueFd() {
        if (m_fd < 0) return;
#ifdef _WIN32
        _close(m_fd);
#else
        close(m_fd);
#endif
    }

    int get() const { return m_fd; }
    explicit operator bool() const { return m_fd >= 0; }
    /** Give the descriptor to something else, which has to close it */
    int release() { return std::exchange(m_fd, -1); }

   private:
    int m_fd;
};

UniqueFd open_log_file(const QString &path) {
#ifdef _WIN32
    int file = -1;
    _wsopen_s(
        &file, QDir::toNativeSeparators(path).toStdWString().c_str(), _O_WRONLY | _O_CREAT | _O_APPEND | _O_BINARY,
        _SH_DENYNO, _S_IREAD | _S_IWRITE);
    return UniqueFd(file);
#else
    return UniqueFd(open(QFile::encodeName(path).constData(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644));
#endif
}

/**
 * The file that is written to, negative if there is none. It stays open until it is replaced or the program ends,
 * because messages are logged and the crash handler can write to it at any time.
 */
std::atomic<int> log_file = -1;
std::mutex log_file_mutex;
QtMessageHandler previous_handler = nullptr;
QLoggingCategory::CategoryFilter previous_filter = nullptr;

void write_log_file(const QByteArray &text) {
    std::lock_guard lock(log_file_mutex);
    if (const int file = log_file; file >= 0) {
#ifdef _WIN32
        _write(file, text.constData(), static_cast<unsigned>(text.size()));
#else
        [[maybe_unused]] const ssize_t written = write(file, text.constData(), text.size());
#endif
    }
}

void handle_message(QtMsgType type, const QMessageLogContext &context, const QString &message) {
    if (log_file >= 0) write_log_file(qFormatLogMessage(type, context, message).toUtf8() + '\n');
    if (previous_handler) previous_handler(type, context, message);
    if (type == QtFatalMsg) CrashHandler::writeBacktrace();
}

dbg_level level_of(const QLoggingCategory &category) {
    if (category.isDebugEnabled()) return lvl_debug;
    if (category.isInfoEnabled()) return lvl_info;
    if (category.isWarningEnabled()) return lvl_warning;
    return category.isCriticalEnabled() ? lvl_error : lvl_unset;
}

/** This is called for all categories each time the rules are changed, by whatever that was done */
void filter_category(QLoggingCategory *category) {
    if (previous_filter) previous_filter(category);
    static std::array<dbg_level, categories.size()> levels = [] {
        std::array<dbg_level, categories.size()> ret;
        ret.fill(lvl_warning);
        return ret;
    }();
    for (size_t i = 0; i < categories.size(); i++) {
        if (&categories[i]() == category) levels[i] = level_of(*category);
    }
    max_debug_level = std::ranges::max(levels);
}
}  // namespace

const QLoggingCategory &NavitLogging::categoryOfFile(const char *path) {
    /* the paths are literals, so that it is enough to compare the pointers */
    static std::shared_mutex mutex;
    static std::unordered_map<const char *, const QLoggingCategory *> known;
    {
        std::shared_lock lock(mutex);
        if (const auto it = known.find(path); it != known.end()) return *it->second;
    }
    const QLoggingCategory &category = find_category(path);
    std::lock_guard lock(mutex);
    known.emplace(path, &category);
    return category;
}

void NavitLogging::init() {
    static bool initialized = false;
    if (initialized) return;
    initialized = true;

    setTimestamps(false);
    previous_handler = qInstallMessageHandler(handle_message);
    for (CategoryFunction category : categories) category();
    /* this calls the filter for all categories, the previous one has been applied to them before */
    previous_filter = QLoggingCategory::installFilter(filter_category);
    setCrashHandler(true);

    const QString path = qEnvironmentVariable("NAVIT_LOGFILE");
    if (!path.isEmpty()) setLogFile(path);
}

void NavitLogging::setLevels(const QList<Level> &levels) {
    QStringList general, special;
    for (const Level &entry : levels) {
        const QString pattern = category_pattern(entry.name);
        if (pattern.isEmpty()) {
            qCWarning(lcConfig) << "There is no logging category" << entry.name;
            continue;
        }
        QStringList &rules = pattern.contains('*') ? general : special;
        const auto add = [&](const char *type, dbg_level level) {
            rules += pattern + '.' + QLatin1String(type) + (entry.level >= level ? "=true" : "=false");
        };
        add("debug", lvl_debug);
        add("info", lvl_info);
        add("warning", lvl_warning);
        add("critical", lvl_error);
    }
    QLoggingCategory::setFilterRules((general + special).join('\n'));
}

void NavitLogging::setTimestamps(bool enabled) {
    /* the environment variable QT_MESSAGE_PATTERN has priority */
    const QString pattern = QStringLiteral("%{type} %{category} %{function}: %{message}");
    qSetMessagePattern(enabled ? "%{time yyyy-MM-dd hh:mm:ss.zzz} " + pattern : pattern);
}

bool NavitLogging::setLogFile(const QString &path) {
    UniqueFd file;
    if (!path.isEmpty()) {
        file = open_log_file(path);
        if (!file) {
            qCWarning(lcConfig) << "Can't write to the log file" << path;
            return false;
        }
    }
    const bool opened = static_cast<bool>(file);
    {
        std::lock_guard lock(log_file_mutex);
        /* nothing writes to the previous file any more when it is closed, at the end of this block */
        const UniqueFd old(log_file.exchange(file.get()));
        CrashHandler::setLogFile(file.release());
    }
    if (opened) write_log_file("Navit log started\n");
    return true;
}

void NavitLogging::setCrashHandler(bool enabled) { CrashHandler::setEnabled(enabled); }

#pragma region C interface

void debug_vprintf(
    dbg_level level, const char *file, int line, const char *function, const char *format, va_list args) {
    const QLoggingCategory &category = NavitLogging::categoryOfFile(file);
    if (level_of(category) < level) return;

    std::array<char, 1024> buffer;
    QByteArray long_text;
    const char *text = buffer.data();
    va_list again;
    va_copy(again, args);
    const int size = vsnprintf(buffer.data(), buffer.size(), format, args);
    if (size >= static_cast<int>(buffer.size())) {
        long_text.resize(size + 1);
        vsnprintf(long_text.data(), long_text.size(), format, again);
        text = long_text.constData();
    }
    va_end(again);
    if (size < 0) text = format;

    const QMessageLogger logger(file, line, function, category.categoryName());
    switch (level) {
        case lvl_debug:
            return logger.debug("%s", text);
        case lvl_info:
            return logger.info("%s", text);
        case lvl_warning:
            return logger.warning("%s", text);
        default:
            return logger.critical("%s", text);
    }
}

void debug_printf(dbg_level level, const char *file, int line, const char *function, const char *format, ...) {
    va_list args;
    va_start(args, format);
    debug_vprintf(level, file, line, function, format, args);
    va_end(args);
}

void debug_assert_fail(const char *file, int line, const char *function, const char *expression) {
    QMessageLogger(file, line, function, NavitLogging::categoryOfFile(file).categoryName())
        .fatal("%s:%d assertion failed: %s", file, line, expression);
}

#pragma endregion
