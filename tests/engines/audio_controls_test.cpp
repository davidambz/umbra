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

#include "engines/audio_controls.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <limits>

using ::testing::FloatEq;
using ::testing::InSequence;
using ::testing::NiceMock;
using umbra::AudioControls;
using umbra::IAudioGainSink;

namespace {

class MockAudioGainSink : public IAudioGainSink {
   public:
    MOCK_METHOD(void, setGain, (float linearGain), (override));
};

}  // namespace

TEST(AudioControls, PushesFullGainToTheSinkOnConstruction) {
    MockAudioGainSink sink;
    EXPECT_CALL(sink, setGain(FloatEq(1.0f)));
    AudioControls controls(sink);
}

TEST(AudioControls, SetVolumeForwardsTheNewGain) {
    NiceMock<MockAudioGainSink> sink;
    AudioControls controls(sink);
    EXPECT_CALL(sink, setGain(FloatEq(0.5f)));
    controls.setVolume(0.5f);
    EXPECT_FLOAT_EQ(controls.volume(), 0.5f);
}

TEST(AudioControls, ClampsVolumeIntoZeroToOne) {
    NiceMock<MockAudioGainSink> sink;
    AudioControls controls(sink);
    {
        InSequence order;
        EXPECT_CALL(sink, setGain(FloatEq(0.0f)));
        EXPECT_CALL(sink, setGain(FloatEq(1.0f)));
    }
    controls.setVolume(-3.0f);
    controls.setVolume(7.0f);
}

TEST(AudioControls, IgnoresNanVolume) {
    NiceMock<MockAudioGainSink> sink;
    AudioControls controls(sink);
    controls.setVolume(0.25f);
    EXPECT_CALL(sink, setGain(::testing::_)).Times(0);
    controls.setVolume(std::numeric_limits<float>::quiet_NaN());
    EXPECT_FLOAT_EQ(controls.volume(), 0.25f);
}

TEST(AudioControls, MuteSilencesAndUnmuteRestoresThePreviousVolume) {
    NiceMock<MockAudioGainSink> sink;
    AudioControls controls(sink);
    controls.setVolume(0.6f);
    {
        InSequence order;
        EXPECT_CALL(sink, setGain(FloatEq(0.0f)));
        EXPECT_CALL(sink, setGain(FloatEq(0.6f)));
    }
    controls.setMuted(true);
    controls.setMuted(false);
}

TEST(AudioControls, VolumeChangesWhileMutedStayMuted) {
    NiceMock<MockAudioGainSink> sink;
    AudioControls controls(sink);
    controls.setMuted(true);
    EXPECT_CALL(sink, setGain(::testing::_)).Times(0);
    controls.setVolume(0.3f);  // effective gain is still 0
    EXPECT_FLOAT_EQ(controls.effectiveGain(), 0.0f);

    EXPECT_CALL(sink, setGain(FloatEq(0.3f)));
    controls.setMuted(false);
}

TEST(AudioControls, DoesNotRepushAnUnchangedGain) {
    NiceMock<MockAudioGainSink> sink;
    AudioControls controls(sink);
    controls.setVolume(0.4f);
    EXPECT_CALL(sink, setGain(::testing::_)).Times(0);
    controls.setVolume(0.4f);
    controls.setMuted(false);
}

TEST(AudioControls, ReapplyResendsTheCurrentGainToARecreatedSink) {
    NiceMock<MockAudioGainSink> sink;
    AudioControls controls(sink);
    controls.setVolume(0.8f);
    EXPECT_CALL(sink, setGain(FloatEq(0.8f)));
    controls.reapply();
}

TEST(VolumePercentToLinearGain, MapsTheEndpointsExactly) {
    EXPECT_FLOAT_EQ(umbra::volumePercentToLinearGain(0), 0.0f);
    EXPECT_FLOAT_EQ(umbra::volumePercentToLinearGain(100), 1.0f);
}

TEST(VolumePercentToLinearGain, UsesASquaredTaper) {
    EXPECT_FLOAT_EQ(umbra::volumePercentToLinearGain(50), 0.25f);
}

TEST(VolumePercentToLinearGain, ClampsOutOfRangePercentages) {
    EXPECT_FLOAT_EQ(umbra::volumePercentToLinearGain(-20), 0.0f);
    EXPECT_FLOAT_EQ(umbra::volumePercentToLinearGain(250), 1.0f);
}
