// Umbra
// Copyright (C) 2026 David Ambrozio
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

#include "engines/playback_clock.h"

#include <algorithm>
#include <cmath>

#include "config/wallpaper_profile.h"

namespace umbra {

PlaybackClock::PlaybackClock(double durationSeconds, int fpsCap)
    : durationSeconds_(durationSeconds),
      frameIntervalSeconds_(fpsCap > 0 ? 1.0 / static_cast<double>(fpsCap) : 0.0) {}

bool PlaybackClock::advance(double deltaSeconds) {
    if (durationSeconds_ > 0.0) {
        const double next = position_ + deltaSeconds * speed_;
        const double wraps = std::floor(next / durationSeconds_);
        loopCount_ += static_cast<long long>(wraps);
        position_ = next - wraps * durationSeconds_;
        if (position_ < 0.0 || position_ >= durationSeconds_) {
            // Floating-point edge right at a boundary.
            position_ = 0.0;
        }
    }

    if (frameIntervalSeconds_ <= 0.0) {
        return true;
    }

    sinceLastFrame_ += deltaSeconds;
    if (sinceLastFrame_ < frameIntervalSeconds_) {
        return false;
    }
    sinceLastFrame_ = std::fmod(sinceLastFrame_, frameIntervalSeconds_);
    return true;
}

void PlaybackClock::setSpeed(double speed) {
    if (std::isnan(speed)) {
        return;
    }
    speed_ = std::clamp(speed, kMinPlaybackSpeed, kMaxPlaybackSpeed);
}

void PlaybackClock::syncTo(double masterTimelineSeconds) {
    if (durationSeconds_ <= 0.0 || !std::isfinite(masterTimelineSeconds) ||
        masterTimelineSeconds <= timelineSeconds()) {
        return;
    }
    const double loops = std::floor(masterTimelineSeconds / durationSeconds_);
    loopCount_ = static_cast<long long>(loops);
    position_ = masterTimelineSeconds - loops * durationSeconds_;
    if (position_ < 0.0 || position_ >= durationSeconds_) {
        position_ = 0.0;
    }
}

double PlaybackClock::timelineSeconds() const {
    return static_cast<double>(loopCount_) * durationSeconds_ + position_;
}

}  // namespace umbra
