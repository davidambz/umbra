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

#include "engines/thumbnail_frame_choice.h"

#include <gtest/gtest.h>

#include <vector>

using namespace umbra;

namespace {

std::vector<std::uint8_t> solidFrame(std::size_t pixels, std::uint8_t b, std::uint8_t g,
                                     std::uint8_t r) {
    std::vector<std::uint8_t> frame;
    for (std::size_t i = 0; i < pixels; ++i) {
        frame.insert(frame.end(), {b, g, r, 255});
    }
    return frame;
}

}  // namespace

TEST(ThumbnailFrameChoice, BlackAndWhiteFramesSitAtTheEnds) {
    const auto black = solidFrame(100, 0, 0, 0);
    const auto white = solidFrame(100, 255, 255, 255);
    EXPECT_DOUBLE_EQ(averageLuma(black.data(), black.size()), 0.0);
    EXPECT_NEAR(averageLuma(white.data(), white.size()), 1.0, 1e-9);
}

TEST(ThumbnailFrameChoice, WeighsGreenAboveRedAboveBlue) {
    const auto green = solidFrame(10, 0, 255, 0);
    const auto red = solidFrame(10, 0, 0, 255);
    const auto blue = solidFrame(10, 255, 0, 0);
    const double g = averageLuma(green.data(), green.size(), 1);
    const double r = averageLuma(red.data(), red.size(), 1);
    const double b = averageLuma(blue.data(), blue.size(), 1);
    EXPECT_GT(g, r);
    EXPECT_GT(r, b);
}

TEST(ThumbnailFrameChoice, ABlackFrameWithASmallLogoIsStillDark) {
    // A rating card: black, with a small bright badge in a corner.
    auto frame = solidFrame(1000, 0, 0, 0);
    for (std::size_t i = 0; i < 30; ++i) {
        frame[i * 4] = frame[i * 4 + 1] = frame[i * 4 + 2] = 255;
    }
    EXPECT_TRUE(isDarkFrame(averageLuma(frame.data(), frame.size(), 1)));
}

TEST(ThumbnailFrameChoice, AnOrdinaryNightSceneIsNotDark) {
    const auto night = solidFrame(100, 90, 60, 30);
    EXPECT_FALSE(isDarkFrame(averageLuma(night.data(), night.size())));
}

TEST(ThumbnailFrameChoice, EmptyInputIsBlack) {
    EXPECT_DOUBLE_EQ(averageLuma(nullptr, 0), 0.0);
    const std::vector<std::uint8_t> partial = {1, 2, 3};
    EXPECT_DOUBLE_EQ(averageLuma(partial.data(), partial.size()), 0.0);
}

TEST(ThumbnailFrameChoice, TriesTheStartThenPointsFurtherIn) {
    EXPECT_EQ(thumbnailCandidatePositions(1000), (std::vector<std::int64_t>{0, 100, 250, 500}));
}

TEST(ThumbnailFrameChoice, OnlyTheStartWhenTheDurationIsUnknown) {
    EXPECT_EQ(thumbnailCandidatePositions(0), std::vector<std::int64_t>{0});
    EXPECT_EQ(thumbnailCandidatePositions(-5), std::vector<std::int64_t>{0});
}
