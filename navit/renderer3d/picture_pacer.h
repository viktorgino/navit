#pragma once

#include <vector>

/**
 * @brief Decides when the next picture of the map is due if there are fewer than the screen can show
 *
 * A picture stays on the screen for a whole number of its refreshes, so 30 pictures per second aren't possible at 50 or
 * 144 Hz. All pictures get the same number, the largest rate that isn't above the limit: 25 at 50 Hz, 28.8 at 144 Hz.
 * Otherwise some would be seen for twice as long as others, and the map would judder.
 *
 * The due times are on a grid with this interval, they don't depend on when the last picture was ready. The grid only
 * fits to the screen if somebody tells it when that has refreshed, see addRefresh(). A picture begins right after a
 * refresh then, and has the most time to get ready for the next one.
 *
 * It has no clock of its own, all times are in seconds of the same one.
 */
class PicturePacer {
   public:
    /** How many times addRefresh() has to be called until the grid fits */
    static constexpr int needed_refreshes = 9;
    /**
     * How long the grid can be used at first, in refreshes, and the longest time in seconds. The screen isn't as exact
     * as the number that the system tells: 59.94 Hz are often called 60 Hz or 59 Hz. The first time is so short that
     * not even half a refresh is missing until the next one, it wouldn't be known how many there were otherwise. Each
     * time tells better how fast the screen really is, so it can wait twice as long afterwards.
     */
    static constexpr double first_refreshes = 12, longest_time = 40;

    /** @param limit In pictures per second, 0 for no limit */
    static int refreshesPerPicture(double refresh_rate, double limit);

    /** What the screen does, and how many pictures there may be. The grid stays where it is. */
    void setRate(double refresh_rate, double limit);
    /** How many refreshes a picture is shown, 1 if there is no limit */
    int refreshes() const { return m_refreshes; }
    /** Time from one picture to the next one in seconds */
    double interval() const { return m_refreshes / m_refresh_rate; }

    /** The screen has just refreshed. Only useful if this is told right after it has happened. */
    void addRefresh(double time);
    /** Whether it isn't known any more when the screen refreshes */
    bool needsRefreshes(double now) const;

    /** Get the time for the next picture if the last one was at `last`: one interval later on the grid */
    double nextTime(double last, double now) const;

   private:
    double m_refresh_rate = 60;
    int m_refreshes = 1;
    double m_refresh = 1 / 60.; /**< Time between two refreshes, as exact as it is known */
    double m_grid = 0;          /**< The time of one of them */
    double m_valid_time = 0;    /**< How long the grid can be used, 0 if it was never checked */
    int m_restarts = 0;         /**< How often the grid was somewhere else than expected */
    std::vector<double> m_times;

    void moveGrid(double grid);
};
