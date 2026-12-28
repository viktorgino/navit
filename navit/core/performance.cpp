#include "performance.h"

#include <algorithm>
#include <thread>
#include <utility>

#include "core/logging.h"

#ifdef Q_OS_WIN
#include <windows.h>
#elif defined(Q_OS_APPLE)
#include <sys/sysctl.h>
#elif defined(Q_OS_UNIX)
#include <unistd.h>
#endif

QString to_string(PerformancePreset preset) {
    switch (preset) {
        case PerformancePreset::Low:
            return QStringLiteral("low");
        case PerformancePreset::Medium:
            return QStringLiteral("medium");
        case PerformancePreset::High:
            break;
    }
    return QStringLiteral("high");
}

std::optional<PerformancePreset> performance_preset(QStringView name) {
    for (const PerformancePreset preset :
         {PerformancePreset::Low, PerformancePreset::Medium, PerformancePreset::High}) {
        if (name == to_string(preset)) return preset;
    }
    return std::nullopt;
}

PerformanceValues performance_values(PerformancePreset preset) {
    switch (preset) {
        case PerformancePreset::Low:
            return {
                .map_cache_mb = 12,
                .tiles = 48,
                .tile_memory_mb = 48,
                .tile_threads = 1,
                .uploads = 1,
                .samples = 1,
                .labels = 150,
                .fade_ms = 0,
                .pictures_per_second = 30,
                .touch_pictures_per_second = 0,
                .smallest_step = 0.25,
                .buildings = false};
        case PerformancePreset::Medium:
            return {
                .map_cache_mb = 24,
                .tiles = 96,
                .tile_memory_mb = 96,
                .tile_threads = 2,
                .uploads = 2,
                .samples = 2,
                .labels = 150,
                .fade_ms = 400,
                .pictures_per_second = 30,
                .touch_pictures_per_second = 0,
                .smallest_step = 0.25,
                .buildings = true};
        case PerformancePreset::High:
            break;
    }
    return {};
}

/* PerformanceValues of the configuration */

static bool is_step(double step) { return step >= 0 && step <= 1; }

std::optional<PerformancePreset> NavitPerformanceConfig::getPreset() const { return performance_preset(preset); }

PerformanceValues NavitPerformanceConfig::values(PerformancePreset of) const {
    PerformanceValues ret = performance_values(of);
    for (std::size_t i = 0; i < numbers.size(); i++) {
        const Number &number = numbers[i];
        if (given[i] && *given[i] >= number.min && *given[i] <= number.max) ret.*number.value = *given[i];
    }
    if (smallest_step && is_step(*smallest_step)) ret.smallest_step = *smallest_step;
    if (buildings) ret.buildings = *buildings;
    /* the graphics hardware only knows these, 8 isn't there everywhere */
    ret.samples = ret.samples >= 8 ? 8 : ret.samples >= 4 ? 4 : ret.samples >= 2 ? 2 : 1;
    return ret;
}

void NavitPerformanceConfig::check() const {
    if (preset != QLatin1StringView("auto") && !getPreset())
        qCWarning(lcConfig) << "The preset of the performance has to be auto, low, medium or high, not" << preset;
    for (std::size_t i = 0; i < numbers.size(); i++) {
        const Number &number = numbers[i];
        if (given[i] && (*given[i] < number.min || *given[i] > number.max))
            qCWarning(lcConfig).nospace() << "The value " << number.name << " of the performance has to be from "
                                          << number.min << " to " << number.max << ", not " << *given[i];
    }
    if (smallest_step && !is_step(*smallest_step))
        qCWarning(lcConfig) << "The value smallest_step of the performance has to be from 0 to 1, not"
                            << *smallest_step;
}

/* The device */

static int memory_in_mb() {
#ifdef Q_OS_WIN
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    return GlobalMemoryStatusEx(&status) ? static_cast<int>(status.ullTotalPhys >> 20) : 0;
#elif defined(Q_OS_APPLE)
    uint64_t bytes = 0;
    size_t size = sizeof(bytes);
    return sysctlbyname("hw.memsize", &bytes, &size, nullptr, 0) == 0 ? static_cast<int>(bytes >> 20) : 0;
#elif defined(Q_OS_UNIX)
    const long pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGESIZE);
    return pages > 0 && size > 0 ? static_cast<int>((static_cast<qint64>(pages) * size) >> 20) : 0;
#else
    return 0;
#endif
}

DeviceInfo DeviceInfo::detect() {
    return {
        .memory_mb = memory_in_mb(), .cores = static_cast<int>(std::thread::hardware_concurrency()), .graphics = {}};
}

static bool contains_any(const QString &text, std::initializer_list<QLatin1StringView> names) {
    return std::ranges::any_of(names, [&](QLatin1StringView name) { return text.contains(name, Qt::CaseInsensitive); });
}

bool DeviceInfo::isSoftware(const QString &graphics) {
    /* the ones of Mesa, of Chromium and Android, and WARP of Windows */
    return contains_any(
        graphics, {QLatin1StringView("llvmpipe"), QLatin1StringView("softpipe"), QLatin1StringView("lavapipe"),
                   QLatin1StringView("swrast"), QLatin1StringView("software rasterizer"),
                   QLatin1StringView("SwiftShader"), QLatin1StringView("Basic Render")});
}

/** Graphics of small boards, which are the slowest part of them: Raspberry Pi, i.MX, and the first ones of Mali */
static bool is_small_graphics(const QString &graphics) {
    return contains_any(
        graphics, {QLatin1StringView("V3D"), QLatin1StringView("VC4"), QLatin1StringView("VideoCore"),
                   QLatin1StringView("Vivante"), QLatin1StringView("Mali-4"), QLatin1StringView("Mali4")});
}

/**
 * The limits are a bit below the sizes that are sold, because the system never shows all of the memory: a board with
 * 4 GB has about 3.8 GB. Nobody has measured them on such a board yet.
 */
PresetChoice choose_preset(const DeviceInfo &device) {
    constexpr int small_memory = 2500, large_memory = 5500;
    if (device.software || DeviceInfo::isSoftware(device.graphics))
        return {PerformancePreset::Low, QStringLiteral("the processor has to draw everything")};
    if (device.memory_mb > 0 && device.memory_mb < small_memory)
        return {PerformancePreset::Low, QStringLiteral("there is little memory")};
    if (is_small_graphics(device.graphics))
        return {PerformancePreset::Medium, QStringLiteral("these are the graphics of a small board")};
    if (device.memory_mb > 0 && device.memory_mb < large_memory)
        return {PerformancePreset::Medium, QStringLiteral("there isn't much memory")};
    if (device.cores > 0 && device.cores < 4)
        return {PerformancePreset::Medium, QStringLiteral("there are only a few cores")};
    return {PerformancePreset::High, QStringLiteral("this device is fast enough")};
}

/* What is used */

Performance::Performance(NavitPerformanceConfig config, DeviceInfo device)
    : m_config(std::move(config)), m_device(std::move(device)) {
    m_config.check();
    choose();
}

QString Performance::toString(Details details) {
    switch (details) {
        case Details::Less:
            return QStringLiteral("less");
        case Details::More:
            return QStringLiteral("more");
        case Details::Automatic:
            break;
    }
    return {};
}

Performance::Details Performance::fromString(const QString &text) {
    for (const Details details : {Details::Less, Details::More}) {
        if (text == toString(details)) return details;
    }
    return Details::Automatic;
}

PresetChoice Performance::chooseAutomatic() const {
    if (const std::optional<PerformancePreset> preset = m_config.getPreset())
        return {*preset, QStringLiteral("the configuration says so")};
    return choose_preset(m_device);
}

void Performance::choose() {
    PresetChoice choice;
    if (m_details == Details::Less)
        choice = {PerformancePreset::Low, QStringLiteral("the user wants less details")};
    else if (m_details == Details::More)
        choice = {PerformancePreset::High, QStringLiteral("the user wants more details")};
    else
        choice = chooseAutomatic();
    m_values = m_config.values(choice.preset);
    /* what draws the pictures is only known later, somebody who reads the log wants to know it as well */
    if (choice.preset == m_preset && choice.reason == m_reason && m_device.graphics == m_logged_graphics) return;
    m_logged_graphics = m_device.graphics;
    m_preset = choice.preset;
    m_reason = choice.reason;
    qCInfo(lcPerformance).noquote().nospace()
        << "The performance is \"" << to_string(m_preset) << "\" because " << m_reason << ". Memory: "
        << (m_device.memory_mb ? QString::number(m_device.memory_mb) + QStringLiteral(" MB")
                               : QStringLiteral("unknown"))
        << ", cores: " << m_device.cores
        << ", graphics: " << (m_device.graphics.isEmpty() ? QStringLiteral("not known yet") : m_device.graphics);
}

PerformanceValues Performance::values() const {
    std::lock_guard lock(m_mutex);
    return m_values;
}

PerformancePreset Performance::preset() const {
    std::lock_guard lock(m_mutex);
    return m_preset;
}

PerformancePreset Performance::automatic() const {
    std::lock_guard lock(m_mutex);
    return chooseAutomatic().preset;
}

DeviceInfo Performance::device() const {
    std::lock_guard lock(m_mutex);
    return m_device;
}

Performance::Details Performance::details() const {
    std::lock_guard lock(m_mutex);
    return m_details;
}

void Performance::setDetails(Details details) {
    {
        std::lock_guard lock(m_mutex);
        if (m_details == details) return;
        m_details = details;
        choose();
    }
    emit changed();
}

void Performance::setGraphics(const QString &graphics, bool software) {
    {
        std::lock_guard lock(m_mutex);
        const bool is_software = software || DeviceInfo::isSoftware(graphics);
        if (m_device.graphics == graphics && m_device.software == is_software) return;
        m_device.graphics = graphics;
        m_device.software = is_software;
        choose();
    }
    emit changed();
}
