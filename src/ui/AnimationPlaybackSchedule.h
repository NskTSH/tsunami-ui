#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

// UI presentation schedule only. The caller supplies a monotonic nanosecond
// clock, making late delivery, pause and speed changes deterministic. Timer
// callbacks never advance the clock by a nominal frame duration.
class AnimationPlaybackSchedule final
{
public:
    bool configure(const std::vector<double>& times)
    {
        clear();
        if (times.size() < 2 || !std::isfinite(times.front()) || times.front() < 0.0) return false;
        std::vector<double> offsets;
        offsets.reserve(times.size());
        for (std::size_t i = 0; i < times.size(); ++i) {
            if (!std::isfinite(times[i]) || times[i] < 0.0 || (i && times[i] <= times[i - 1])) return false;
            const double offset = times[i] - times.front();
            if (!std::isfinite(offset) || (i && offset <= offsets.back())) return false;
            offsets.push_back(offset);
        }
        // A loop holds the final sample for the preceding sample interval,
        // matching the explicit tail policy of the physical-time video export.
        const double duration = offsets.back() + (offsets.back() - offsets[offsets.size() - 2]);
        if (!std::isfinite(duration) || duration <= offsets.back()) return false;
        offsets_ = std::move(offsets);
        duration_ = duration;
        return true;
    }

    void clear()
    {
        offsets_.clear();
        duration_ = position_ = 0.0;
        anchor_ = 0;
        running_ = false;
    }

    bool valid() const { return offsets_.size() > 1; }
    bool running() const { return running_; }
    bool looping() const { return loop_; }
    double speed() const { return speed_; }

    void play(std::int64_t now)
    {
        if (!valid() || running_) return;
        anchor_ = now;
        running_ = true;
    }

    void pause(std::int64_t now)
    {
        position_ = position(now);
        anchor_ = now;
        running_ = false;
    }

    bool setSpeed(double speed, std::int64_t now)
    {
        if (!std::isfinite(speed) || speed <= 0.0) return false;
        position_ = position(now);
        anchor_ = now;
        speed_ = speed;
        return true;
    }

    void setLooping(bool loop, std::int64_t now)
    {
        position_ = position(now);
        anchor_ = now;
        loop_ = loop;
    }

    bool seek(int frame, std::int64_t now)
    {
        if (frame < 0 || static_cast<std::size_t>(frame) >= offsets_.size()) return false;
        position_ = offsets_[static_cast<std::size_t>(frame)];
        anchor_ = now;
        return true;
    }

    double position(std::int64_t now) const
    {
        if (!valid()) return 0.0;
        const long double elapsed = running_ && now > anchor_
            ? (static_cast<long double>(now) - static_cast<long double>(anchor_)) / 1000000000.0L : 0.0L;
        const long double value = static_cast<long double>(position_) + elapsed * speed_;
        if (!loop_) return static_cast<double>(std::min(value, static_cast<long double>(offsets_.back())));
        return static_cast<double>(std::fmod(value, static_cast<long double>(duration_)));
    }

    int frameAt(std::int64_t now) const
    {
        if (!valid()) return 0;
        const auto found = std::upper_bound(offsets_.begin(), offsets_.end(), position(now));
        return static_cast<int>(std::distance(offsets_.begin(), found)) - 1;
    }

    bool finished(std::int64_t now) const
    {
        return valid() && !loop_ && position(now) >= offsets_.back();
    }

    int millisecondsUntilNext(std::int64_t now) const
    {
        if (!valid() || !running_ || finished(now)) return 0;
        const double current = position(now);
        const auto next = std::upper_bound(offsets_.begin(), offsets_.end(), current);
        const double target = next == offsets_.end() ? duration_ : *next;
        const double milliseconds = std::ceil((target - current) * 1000.0 / speed_);
        if (!std::isfinite(milliseconds) || milliseconds >= std::numeric_limits<int>::max())
            return std::numeric_limits<int>::max();
        return std::max(1, static_cast<int>(milliseconds));
    }

private:
    std::vector<double> offsets_;
    double duration_ = 0.0;
    double position_ = 0.0;
    double speed_ = 1.0;
    std::int64_t anchor_ = 0;
    bool loop_ = true;
    bool running_ = false;
};
