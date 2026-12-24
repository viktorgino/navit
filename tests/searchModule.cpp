#include <QString>

#include "map/package/safe_database.h"

/**
 * @brief A library that uses SQLite, like the plugin that searches in packages
 *
 * test_safe_database looks at what can be seen of SQLite from outside.
 */
extern "C" Q_DECL_EXPORT bool can_open_search_index(const char *path) {
    QString error;
    return SafeDatabase::open(QString::fromUtf8(path), error) != nullptr;
}
