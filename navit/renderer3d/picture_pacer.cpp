#include "picture_pacer.h"

#include <algorithm>
#include <cmath>

/** Before this part of a refresh, the picture is counted to the last one. Timers are never exact. */
static constexpr double tolerance = 0.05;
/** The same, a picture begins this much after a refresh so that it is never before it. The grid isn't exact. */
static constexpr double margin = 0.15;

int PicturePacer::refreshesPerPicture(double refresh_rate, double limit) {
    if (limit <= 0) return 1;
    /* a screen with 59.94 Hz is one with 60 Hz, and one with 60.3 Hz as well */
    return std::max(1, static_cast<int>(std::ceil(refresh_rate / limit - tolerance)));
}

void PicturePacer::setRate(double refresh_rate, double limit) {
    /* some systems don't know it, or tell nonsense */
    if (!(refresh_rate >= 10 && refresh_rate <= 1000)) refresh_rate = 60;
    if (refresh_rate != m_refresh_rate) {
        m_refresh = 1 / refresh_rate;
        m_valid_time = 0;
        m_times.clear();
    }
    m_refresh_rate = refresh_rate;
    m_refreshes = refreshesPerPicture(refresh_rate, limit);
}

void PicturePacer::addRefresh(double time) {
    m_times.push_back(time);
    if (m_times.size() < needed_refreshes) return;
    /* The first ones don't wait for the screen, a few pictures can be prepared in advance. Something else can delay a
     * single one, so the middle one of the differences is used. */
    m_times.erase(m_times.begin(), m_times.begin() + needed_refreshes / 3);
    std::vector<double> late;
    for (const double other : m_times) late.push_back(std::remainder(other - time, m_refresh));
    std::ranges::nth_element(late, late.begin() + late.size() / 2);
    m_times.clear();
    const double grid = time + late[late.size() / 2], passed = grid - m_grid;
    if (m_valid_time > 0 && passed > 0 && passed < 2 * m_valid_time) {
        /* no system is wrong by more than this, something else has happened then */
        constexpr double largest_error = 0.01;
        const double refresh = passed / std::round(passed / m_refresh);
        if (std::abs(refresh * m_refresh_rate - 1) < largest_error) m_refresh = refresh;
        m_valid_time = std::min(m_valid_time * 2, longest_time);
    }
    else {
        m_valid_time = first_time;
    }
    m_grid = grid;
}

bool PicturePacer::needsRefreshes(double now) const { return m_valid_time == 0 || now - m_grid > m_valid_time; }

double PicturePacer::nextTime(double last, double now) const {
    const double grid = m_grid + margin * m_refresh;
    /* the timer was a bit late for the last one, that doesn't move the next one */
    const double number = std::round((last - grid) / m_refresh - 0.25) + m_refreshes;
    const double next = grid + number * m_refresh;
    /* pictures were left out, the next one is due with the next refresh */
    return next >= now ? next : grid + std::ceil((now - grid) / m_refresh) * m_refresh;
}
