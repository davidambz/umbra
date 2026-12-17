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

#pragma once

namespace umbra {

// Tracks looped video playback position and paces decoding against an fps
// cap, independent of any Media Foundation decode call — this is the part
// of VideoEngine's behavior that's pure logic and unit-testable without a
// live decoder (see VideoEngine, which owns one of these and only calls
// into Media Foundation when advance() says a new frame is due).
class PlaybackClock {
   public:
    // durationSeconds is the clip's total length; playback loops back to 0
    // once positionSeconds() would reach it. A non-positive durationSeconds
    // disables looping (position stays pinned at 0). fpsCap <= 0 means
    // uncapped: every advance() call is due a new frame.
    explicit PlaybackClock(double durationSeconds, int fpsCap = 60);

    // Advances playback time by deltaSeconds * speed(), looping position
    // as needed. Returns true if enough wall-clock time (deltaSeconds
    // itself, not speed-scaled — the fps cap limits how often frames are
    // drawn, not how much media time they cover) has accumulated since
    // the last due frame that the caller should decode a new one.
    bool advance(double deltaSeconds);

    // Playback speed multiplier (#121), clamped to
    // [kMinPlaybackSpeed, kMaxPlaybackSpeed]; NaN is ignored.
    void setSpeed(double speed);
    double speed() const { return speed_; }

    // Re-anchors playback onto an external master clock — VideoEngine's
    // audio output once it's playing (#119), or a mirrored monitor
    // following the primary — so video follows what's actually audible
    // instead of drifting against it. masterTimelineSeconds is monotonic
    // media time since playback started (it keeps counting up across
    // loops: loopCount() and positionSeconds() are derived from it).
    //
    // Moves in either direction: this clock advances by the caller's
    // nominal tick time, which can run ahead of the master (timer ticks
    // shorter than assumed, an audio underrun), and a forward-only sync
    // would let that lead build up for the rest of the session. A
    // master behind the clock just holds video on its current frame
    // until the master catches up.
    void syncTo(double masterTimelineSeconds);

    // Media time within the current loop, in [0, durationSeconds).
    double positionSeconds() const { return position_; }
    // How many times playback has wrapped back to the start.
    long long loopCount() const { return loopCount_; }
    // loopCount() * durationSeconds + positionSeconds().
    double timelineSeconds() const;

   private:
    double durationSeconds_;
    double frameIntervalSeconds_;
    double speed_ = 1.0;
    double position_ = 0.0;
    long long loopCount_ = 0;
    double sinceLastFrame_ = 0.0;
};

}  // namespace umbra
