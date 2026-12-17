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

#include <gtest/gtest.h>

#include <cmath>

using umbra::PlaybackClock;

TEST(PlaybackClock, PositionAdvancesByDeltaSeconds) {
    PlaybackClock clock(10.0, /*fpsCap=*/0);
    clock.advance(2.5);
    EXPECT_DOUBLE_EQ(clock.positionSeconds(), 2.5);
}

TEST(PlaybackClock, PositionLoopsBackAfterDuration) {
    PlaybackClock clock(4.0, /*fpsCap=*/0);
    clock.advance(3.0);
    clock.advance(3.0);
    EXPECT_DOUBLE_EQ(clock.positionSeconds(), 2.0);
}

TEST(PlaybackClock, ZeroDurationDisablesLooping) {
    PlaybackClock clock(0.0, /*fpsCap=*/0);
    clock.advance(5.0);
    EXPECT_DOUBLE_EQ(clock.positionSeconds(), 0.0);
}

TEST(PlaybackClock, UncappedFpsIsAlwaysDueANewFrame) {
    PlaybackClock clock(10.0, /*fpsCap=*/0);
    EXPECT_TRUE(clock.advance(0.001));
    EXPECT_TRUE(clock.advance(0.001));
}

TEST(PlaybackClock, CappedFpsWithholdsFrameUntilIntervalElapses) {
    PlaybackClock clock(10.0, /*fpsCap=*/10);  // one frame due every 0.1s
    EXPECT_FALSE(clock.advance(0.05));
    EXPECT_TRUE(clock.advance(0.06));  // 0.11s total, clears the 0.1s interval
}

TEST(PlaybackClock, CappedFpsCanProduceMultipleDueFramesAcrossOneLargeAdvance) {
    PlaybackClock clock(10.0, /*fpsCap=*/10);
    EXPECT_TRUE(clock.advance(0.36));
    // 0.36s / 0.1s interval leaves ~0.06s of remainder before the next is due.
    EXPECT_FALSE(clock.advance(0.03));
    EXPECT_TRUE(clock.advance(0.03));
}

TEST(PlaybackClock, SpeedScalesMediaTimeButNotFramePacing) {
    PlaybackClock clock(10.0, /*fpsCap=*/10);
    clock.setSpeed(2.0);
    EXPECT_TRUE(clock.advance(0.1));
    EXPECT_DOUBLE_EQ(clock.positionSeconds(), 0.2);
    // Frame pacing still follows real elapsed time: 0.05s more isn't a
    // full 0.1s interval, even though it covers 0.1s of media time.
    EXPECT_FALSE(clock.advance(0.05));
}

TEST(PlaybackClock, SpeedIsClampedToTheSupportedRange) {
    PlaybackClock clock(10.0, /*fpsCap=*/0);
    clock.setSpeed(0.0);
    EXPECT_DOUBLE_EQ(clock.speed(), 0.25);
    clock.setSpeed(-1.0);
    EXPECT_DOUBLE_EQ(clock.speed(), 0.25);
    clock.setSpeed(5.0);
    EXPECT_DOUBLE_EQ(clock.speed(), 2.0);
}

TEST(PlaybackClock, CountsLoops) {
    PlaybackClock clock(4.0, /*fpsCap=*/0);
    clock.advance(3.0);
    EXPECT_EQ(clock.loopCount(), 0);
    clock.advance(3.0);
    EXPECT_EQ(clock.loopCount(), 1);
    clock.advance(9.0);  // 2.0 + 9.0 = 11.0 -> two more wraps
    EXPECT_EQ(clock.loopCount(), 3);
    EXPECT_DOUBLE_EQ(clock.positionSeconds(), 3.0);
    EXPECT_DOUBLE_EQ(clock.timelineSeconds(), 15.0);
}

TEST(PlaybackClock, SyncToJumpsForwardOntoTheMasterTimeline) {
    PlaybackClock clock(4.0, /*fpsCap=*/0);
    clock.advance(1.0);
    clock.syncTo(9.5);
    EXPECT_EQ(clock.loopCount(), 2);
    EXPECT_DOUBLE_EQ(clock.positionSeconds(), 1.5);
}

TEST(PlaybackClock, SyncToPullsTheClockBackWhenItRanAheadOfTheMaster) {
    // A clock fed nominal tick times can run ahead of the audio; staying
    // ahead forever would leave video permanently out of sync.
    PlaybackClock clock(4.0, /*fpsCap=*/0);
    clock.advance(5.0);
    clock.syncTo(4.5);
    EXPECT_EQ(clock.loopCount(), 1);
    EXPECT_DOUBLE_EQ(clock.positionSeconds(), 0.5);
}

TEST(PlaybackClock, SyncToCanMoveBackAcrossTheLoopPoint) {
    PlaybackClock clock(4.0, /*fpsCap=*/0);
    clock.advance(4.1);
    clock.syncTo(3.9);
    EXPECT_EQ(clock.loopCount(), 0);
    EXPECT_NEAR(clock.positionSeconds(), 3.9, 1e-9);
}

TEST(PlaybackClock, SyncToIgnoresInvalidTimelines) {
    PlaybackClock clock(4.0, /*fpsCap=*/0);
    clock.advance(1.0);
    clock.syncTo(-1.0);
    clock.syncTo(std::nan(""));
    EXPECT_DOUBLE_EQ(clock.positionSeconds(), 1.0);
}

TEST(PlaybackClock, SyncToIsANoOpWithoutAKnownDuration) {
    PlaybackClock clock(0.0, /*fpsCap=*/0);
    clock.syncTo(3.0);
    EXPECT_DOUBLE_EQ(clock.positionSeconds(), 0.0);
}
