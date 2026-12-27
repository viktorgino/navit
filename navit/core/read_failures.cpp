#include "core/read_failures.h"

#include <mutex>
#include <utility>

#include "core/logging.h"
#include "core/mapped_file.h"

static std::mutex failures_mutex;
static QStringList failures;

void ReadFailures::report(const QString &file) {
    {
        const std::lock_guard lock(failures_mutex);
        if (failures.contains(file)) return;
        failures << file;
    }
    qCWarning(lcMap) << "Can't read" << file;
}

QStringList ReadFailures::take() {
    QStringList ret = MappedFile::failures();
    const std::lock_guard lock(failures_mutex);
    return ret + std::exchange(failures, {});
}
