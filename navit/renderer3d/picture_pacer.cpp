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
        m_restarts = 0;
        m_times.clear();
    }
    m_refresh_rate = refresh_rate;
    m_refreshes = refreshesPerPicture(refresh_rate, limit);
}

void PicturePacer::addRefresh(double time) {
    /* a short movement has ended before there were enough of them, they don't tell anything about this one */
    if (!m_times.empty() && time - m_times.back() > needed_refreshes / m_refresh_rate) m_times.clear();
    m_times.push_back(time);
    if (m_times.size() < needed_refreshes) return;
    /* The first ones don't wait for the screen, a few pictures can be prepared in advance. Something else can delay a
     * single one, so the middle one of the differences is used. */
    m_times.erase(m_times.begin(), m_times.begin() + needed_refreshes / 3);
    std::vector<double> late;
    for (const double other : m_times) late.push_back(std::remainder(other - time, m_refresh));
    std::ranges::nth_element(late, late.begin() + late.size() / 2);
    m_times.clear();
    moveGrid(time + late[late.size() / 2]);
}

/** Find out how fast the screen really is from the time that has passed since the last grid */
void PicturePacer::moveGrid(double grid) {
    const double first_time = first_refreshes / m_refresh_rate, passed = grid - m_grid;
    const bool is_first = m_valid_time <= first_time;
    /* The map stood still if it is much longer. The refreshes to find the grid and a picture before them belong to it.
     */
    const double longest = 2 * m_valid_time + (needed_refreshes + m_refreshes) / m_refresh_rate;
    if (m_valid_time == 0 || passed <= 0 || passed > longest) {
        /* what is known about the screen stays right */
        if (is_first) m_valid_time = first_time;
        m_grid = grid;
        return;
    }
    /* no system is wrong by more than this, 59.94 Hz are called 59 Hz */
    constexpr double largest_error = 0.017;
    const double refresh = passed / std::round(passed / m_refresh);
    const bool is_possible = std::abs(refresh * m_refresh_rate - 1) < largest_error;
    /* It was nearly right before if this isn't the first time. The number of the refreshes was wrong otherwise, and
     * each later time would agree with that. */
    const bool is_expected = is_first || std::abs(std::remainder(passed, m_refresh)) < m_refresh / 4;
    m_grid = grid;
    constexpr int most_restarts = 3;
    if (is_possible && is_expected) {
        m_refresh = refresh;
    }
    else if (m_restarts < most_restarts) {
        /* this isn't done again and again on a screen without a fixed rate, it needs all of its pictures */
        m_restarts++;
        m_refresh = 1 / m_refresh_rate;
        m_valid_time = first_time;
        return;
    }
    m_valid_time = std::min(m_valid_time * 2, longest_time);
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
