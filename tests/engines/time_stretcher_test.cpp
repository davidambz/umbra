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

#include "engines/time_stretcher.h"

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <vector>

using umbra::TimeStretcher;

namespace {

constexpr int kRate = 48000;

std::vector<float> sine(double frequency, size_t frames, int channels) {
    std::vector<float> samples(frames * channels);
    for (size_t i = 0; i < frames; ++i) {
        const float value = static_cast<float>(
            0.5 * std::sin(2.0 * std::numbers::pi * frequency * static_cast<double>(i) / kRate));
        for (int c = 0; c < channels; ++c) {
            samples[i * channels + c] = value;
        }
    }
    return samples;
}

std::vector<float> stretchAll(TimeStretcher& stretcher, const std::vector<float>& input,
                              int channels) {
    // Pushed in uneven chunks, like decoded Media Foundation samples.
    const size_t frames = input.size() / channels;
    std::vector<float> output;
    std::vector<float> scratch(4096 * channels);
    size_t pushed = 0;
    size_t chunk = 700;
    while (pushed < frames) {
        const size_t count = std::min(chunk, frames - pushed);
        stretcher.push(input.data() + pushed * channels, count);
        pushed += count;
        chunk = chunk == 700 ? 1213 : 700;
        size_t got = 0;
        while ((got = stretcher.pull(scratch.data(), 4096)) > 0) {
            output.insert(output.end(), scratch.begin(), scratch.begin() + got * channels);
        }
    }
    return output;
}

// Rising zero crossings per second of channel 0, skipping the first and
// last tenth (fade-in / unfinished tail).
double estimateFrequency(const std::vector<float>& samples, int channels) {
    const size_t frames = samples.size() / channels;
    const size_t begin = frames / 10;
    const size_t end = frames - frames / 10;
    int crossings = 0;
    for (size_t i = begin + 1; i < end; ++i) {
        if (samples[(i - 1) * channels] < 0.0f && samples[i * channels] >= 0.0f) {
            ++crossings;
        }
    }
    return crossings * static_cast<double>(kRate) / static_cast<double>(end - begin);
}

}  // namespace

TEST(TimeStretcher, NormalSpeedReproducesTheInput) {
    TimeStretcher stretcher(kRate, 2);
    const auto input = sine(440.0, kRate, 2);
    const auto output = stretchAll(stretcher, input, 2);

    ASSERT_GT(output.size(), input.size() / 2);
    // Past the first half-segment fade-in, every sample matches.
    const size_t skip = stretcher.segmentFrames() * 2;
    for (size_t i = skip; i < output.size(); ++i) {
        ASSERT_NEAR(output[i], input[i], 1e-4f) << "at sample " << i;
    }
}

TEST(TimeStretcher, DoubleSpeedHalvesTheDuration) {
    TimeStretcher stretcher(kRate, 1);
    stretcher.setSpeed(2.0);
    const auto output = stretchAll(stretcher, sine(440.0, kRate * 2, 1), 1);
    EXPECT_NEAR(static_cast<double>(output.size()), kRate, kRate * 0.05);
}

TEST(TimeStretcher, HalfSpeedDoublesTheDuration) {
    TimeStretcher stretcher(kRate, 1);
    stretcher.setSpeed(0.5);
    const auto output = stretchAll(stretcher, sine(440.0, kRate, 1), 1);
    // The tail end of the input is still held back as lookahead (one
    // segment plus the search window, ~50ms of input = ~100ms of output
    // at half speed), so the output falls slightly short of exactly 2x.
    EXPECT_NEAR(static_cast<double>(output.size()), kRate * 2, kRate * 0.1);
}

TEST(TimeStretcher, PreservesPitchWhenSpedUp) {
    TimeStretcher stretcher(kRate, 2);
    stretcher.setSpeed(1.75);
    const auto output = stretchAll(stretcher, sine(440.0, kRate * 2, 2), 2);
    EXPECT_NEAR(estimateFrequency(output, 2), 440.0, 440.0 * 0.03);
}

TEST(TimeStretcher, PreservesPitchWhenSlowedDown) {
    TimeStretcher stretcher(kRate, 1);
    stretcher.setSpeed(0.25);
    const auto output = stretchAll(stretcher, sine(300.0, kRate, 1), 1);
    EXPECT_NEAR(estimateFrequency(output, 1), 300.0, 300.0 * 0.03);
}

TEST(TimeStretcher, SourcePositionAdvancesBySpeedTimesFramesPulled) {
    TimeStretcher stretcher(kRate, 1);
    stretcher.setSpeed(1.5);
    const auto input = sine(220.0, kRate * 2, 1);
    stretcher.push(input.data(), input.size());

    std::vector<float> scratch(kRate / 2);
    const size_t pulled = stretcher.pull(scratch.data(), scratch.size());
    ASSERT_EQ(pulled, scratch.size());
    EXPECT_NEAR(stretcher.sourcePositionFrames(), pulled * 1.5,
                static_cast<double>(stretcher.segmentFrames()));
}

TEST(TimeStretcher, ClampsSpeedToTheSupportedRange) {
    TimeStretcher stretcher(kRate, 1);
    stretcher.setSpeed(0.0);
    EXPECT_DOUBLE_EQ(stretcher.speed(), 0.25);
    stretcher.setSpeed(10.0);
    EXPECT_DOUBLE_EQ(stretcher.speed(), 2.0);
    stretcher.setSpeed(std::nan(""));
    EXPECT_DOUBLE_EQ(stretcher.speed(), 2.0);
}

TEST(TimeStretcher, PushSilenceCountsTowardInputFrames) {
    TimeStretcher stretcher(kRate, 2);
    stretcher.pushSilence(1000);
    EXPECT_EQ(stretcher.inputFramesPushed(), 1000u);
}
