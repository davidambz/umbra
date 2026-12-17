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

#include "config/wallpaper_profile.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>

using umbra::WallpaperProfile;
using umbra::WallpaperType;

TEST(WallpaperProfile, DefaultIsInvalidWithoutPath) {
    WallpaperProfile profile;
    EXPECT_FALSE(profile.isValid());
}

TEST(WallpaperProfile, ValidWhenPathAndFpsCapAreSet) {
    WallpaperProfile profile;
    profile.path = "C:/wallpapers/rain.mp4";
    profile.fpsCap = 30;
    EXPECT_TRUE(profile.isValid());
}

TEST(WallpaperProfile, InvalidWithZeroFpsCap) {
    WallpaperProfile profile;
    profile.path = "C:/wallpapers/rain.mp4";
    profile.fpsCap = 0;
    EXPECT_FALSE(profile.isValid());
}

TEST(WallpaperProfile, IsPlaylistIsFalseByDefault) {
    WallpaperProfile profile;
    EXPECT_FALSE(profile.isPlaylist());
}

TEST(WallpaperProfile, IsPlaylistIsTrueWhenPlaylistPathsIsNonEmpty) {
    WallpaperProfile profile;
    profile.path = "C:/wallpapers/rain.mp4";
    profile.playlistPaths = {"C:/wallpapers/rain.mp4", "C:/wallpapers/snow.mp4"};
    EXPECT_TRUE(profile.isPlaylist());
}

TEST(WallpaperProfile, InvalidWithNonPositivePlaylistIntervalWhenActingAsAPlaylist) {
    WallpaperProfile profile;
    profile.path = "C:/wallpapers/rain.mp4";
    profile.playlistPaths = {"C:/wallpapers/rain.mp4"};
    profile.playlistIntervalSeconds = 0;
    EXPECT_FALSE(profile.isValid());
}

TEST(WallpaperType, RoundTripsThroughString) {
    EXPECT_EQ(umbra::toString(WallpaperType::Video), "video");
    EXPECT_EQ(umbra::toString(WallpaperType::Image), "image");
    EXPECT_EQ(umbra::toString(WallpaperType::Web), "web");

    EXPECT_EQ(umbra::wallpaperTypeFromString("video"), WallpaperType::Video);
    EXPECT_EQ(umbra::wallpaperTypeFromString("image"), WallpaperType::Image);
    EXPECT_EQ(umbra::wallpaperTypeFromString("web"), WallpaperType::Web);
}

TEST(WallpaperType, ThrowsOnUnknownString) {
    EXPECT_THROW(umbra::wallpaperTypeFromString("bogus"), std::invalid_argument);
}

TEST(WallpaperProfile, PlaybackFieldsDefaultToFullVolumeUnmutedNormalSpeed) {
    WallpaperProfile profile;
    EXPECT_EQ(profile.volume, 100);
    EXPECT_FALSE(profile.muted);
    EXPECT_DOUBLE_EQ(profile.playbackSpeed, 1.0);
}

TEST(WallpaperProfile, InvalidWithAnOutOfRangeVolume) {
    WallpaperProfile profile;
    profile.path = "C:/wallpapers/rain.mp4";
    profile.volume = -1;
    EXPECT_FALSE(profile.isValid());
    profile.volume = 101;
    EXPECT_FALSE(profile.isValid());
}

TEST(WallpaperProfile, InvalidWithAnOutOfRangePlaybackSpeed) {
    WallpaperProfile profile;
    profile.path = "C:/wallpapers/rain.mp4";
    profile.playbackSpeed = 0.0;
    EXPECT_FALSE(profile.isValid());
    profile.playbackSpeed = 2.5;
    EXPECT_FALSE(profile.isValid());
}

TEST(PlaybackRanges, ValidatesVolume) {
    EXPECT_TRUE(umbra::isValidVolume(0));
    EXPECT_TRUE(umbra::isValidVolume(100));
    EXPECT_FALSE(umbra::isValidVolume(-1));
    EXPECT_FALSE(umbra::isValidVolume(101));
}

TEST(PlaybackRanges, ValidatesPlaybackSpeed) {
    EXPECT_TRUE(umbra::isValidPlaybackSpeed(0.25));
    EXPECT_TRUE(umbra::isValidPlaybackSpeed(1.0));
    EXPECT_TRUE(umbra::isValidPlaybackSpeed(2.0));
    EXPECT_FALSE(umbra::isValidPlaybackSpeed(0.0));
    EXPECT_FALSE(umbra::isValidPlaybackSpeed(-1.0));
    EXPECT_FALSE(umbra::isValidPlaybackSpeed(2.01));
    EXPECT_FALSE(umbra::isValidPlaybackSpeed(std::nan("")));
    EXPECT_FALSE(umbra::isValidPlaybackSpeed(std::numeric_limits<double>::infinity()));
}

TEST(PlaybackRanges, ClampsHandEditedValues) {
    EXPECT_EQ(umbra::clampVolume(-5), 0);
    EXPECT_EQ(umbra::clampVolume(500), 100);
    EXPECT_DOUBLE_EQ(umbra::clampPlaybackSpeed(0.0), 0.25);
    EXPECT_DOUBLE_EQ(umbra::clampPlaybackSpeed(9.0), 2.0);
    EXPECT_DOUBLE_EQ(umbra::clampPlaybackSpeed(std::nan("")), 1.0);
}
