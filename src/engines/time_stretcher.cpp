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

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numbers>

#include "config/wallpaper_profile.h"

namespace umbra {

namespace {

// ~40ms segments with 50% overlap and a ±10ms alignment search — the
// usual WSOLA ballpark for music/speech: long enough to span a few
// periods of anything audible, short enough that transients don't smear.
constexpr double kSegmentSeconds = 0.040;
constexpr double kSearchSeconds = 0.010;
// The similarity search compares every kSearchStride-th candidate offset
// over every kSearchStride-th sample — a 4x cost cut that's inaudible at
// these segment sizes and keeps the per-hop work well under a
// millisecond even for 48kHz stereo.
constexpr long long kSearchStride = 2;

}  // namespace

TimeStretcher::TimeStretcher(int sampleRate, int channels)
    : channels_(std::max(1, channels)),
      segmentFrames_(std::max<size_t>(
          8, static_cast<size_t>(std::lround(std::max(1, sampleRate) * kSegmentSeconds)) &
                 ~size_t{1})),
      hopFrames_(segmentFrames_ / 2),
      searchFrames_(std::max<long long>(1, std::lround(std::max(1, sampleRate) * kSearchSeconds))),
      window_(segmentFrames_),
      accumulator_(segmentFrames_ * static_cast<size_t>(channels_), 0.0f) {
    // Periodic Hann: at 50% overlap consecutive windows sum to exactly 1,
    // so unaltered (speed 1.0) segments reconstruct the input unchanged.
    for (size_t i = 0; i < segmentFrames_; ++i) {
        window_[i] = static_cast<float>(
            0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(i) /
                                 static_cast<double>(segmentFrames_)));
    }
}

void TimeStretcher::setSpeed(double speed) {
    if (std::isnan(speed)) {
        return;
    }
    speed_ = std::clamp(speed, kMinPlaybackSpeed, kMaxPlaybackSpeed);
}

void TimeStretcher::push(const float* interleaved, size_t frameCount) {
    input_.insert(input_.end(), interleaved, interleaved + frameCount * channels_);
    process();
}

void TimeStretcher::pushSilence(size_t frameCount) {
    input_.insert(input_.end(), frameCount * channels_, 0.0f);
    process();
}

size_t TimeStretcher::pull(float* out, size_t maxFrames) {
    size_t written = 0;
    while (written < maxFrames && !output_.empty()) {
        OutputBlock& block = output_.front();
        const size_t blockFrames = block.samples.size() / channels_;
        const size_t take = std::min(maxFrames - written, blockFrames - block.consumedFrames);
        std::memcpy(out + written * channels_,
                    block.samples.data() + block.consumedFrames * channels_,
                    take * channels_ * sizeof(float));
        written += take;
        block.consumedFrames += take;
        if (block.consumedFrames == blockFrames) {
            output_.pop_front();
        }
    }
    return written;
}

double TimeStretcher::sourcePositionFrames() const {
    if (output_.empty()) {
        return analysisPosition_;
    }
    const OutputBlock& block = output_.front();
    return block.sourcePosition + static_cast<double>(block.consumedFrames) * block.speed;
}

float TimeStretcher::monoAt(long long absoluteFrame) const {
    const size_t base = static_cast<size_t>(absoluteFrame - static_cast<long long>(inputOffset_)) *
                        static_cast<size_t>(channels_);
    float sum = 0.0f;
    for (int c = 0; c < channels_; ++c) {
        sum += input_[base + c];
    }
    return sum;
}

long long TimeStretcher::bestOffset(long long nominal, long long natural) const {
    // Normalized cross-correlation between the natural continuation of the
    // previous segment and each candidate start around nominal, over the
    // overlapping half — the part that actually gets cross-faded.
    const long long lowest = static_cast<long long>(inputOffset_);
    long long best = 0;
    double bestScore = -1e300;
    for (long long offset = -searchFrames_; offset <= searchFrames_; offset += kSearchStride) {
        const long long candidate = nominal + offset;
        if (candidate < lowest) {
            continue;
        }
        double dot = 0.0;
        double energy = 1e-9;
        for (size_t i = 0; i < hopFrames_; i += kSearchStride) {
            const double a = monoAt(natural + static_cast<long long>(i));
            const double b = monoAt(candidate + static_cast<long long>(i));
            dot += a * b;
            energy += b * b;
        }
        const double score = dot / std::sqrt(energy);
        if (score > bestScore) {
            bestScore = score;
            best = offset;
        }
    }
    return best;
}

void TimeStretcher::process() {
    const long long available =
        static_cast<long long>(inputOffset_ + input_.size() / static_cast<size_t>(channels_));
    const size_t stride = static_cast<size_t>(channels_);

    for (;;) {
        const long long nominal = std::llround(analysisPosition_);
        const long long natural = previousSegmentStart_ < 0
                                      ? nominal
                                      : previousSegmentStart_ + static_cast<long long>(hopFrames_);
        const bool aligned = natural == nominal;
        // Everything this step could read: the searched segment (up to
        // searchFrames_ past nominal, plus its full length) and the
        // natural-continuation reference.
        const long long needed = std::max(
            nominal + (aligned ? 0 : searchFrames_) + static_cast<long long>(segmentFrames_),
            natural + static_cast<long long>(hopFrames_));
        if (needed > available) {
            break;
        }

        const long long start =
            std::max(static_cast<long long>(inputOffset_),
                     aligned ? nominal : nominal + bestOffset(nominal, natural));

        const size_t base =
            static_cast<size_t>(start - static_cast<long long>(inputOffset_)) * stride;
        for (size_t i = 0; i < segmentFrames_; ++i) {
            for (size_t c = 0; c < stride; ++c) {
                accumulator_[i * stride + c] += window_[i] * input_[base + i * stride + c];
            }
        }

        // The first hop of the accumulator has now received both of its
        // overlapping windows — it's final.
        OutputBlock block;
        block.samples.assign(
            accumulator_.begin(),
            accumulator_.begin() + static_cast<std::ptrdiff_t>(hopFrames_ * stride));
        block.sourcePosition = static_cast<double>(start);
        block.speed = speed_;
        output_.push_back(std::move(block));

        std::move(accumulator_.begin() + static_cast<std::ptrdiff_t>(hopFrames_ * stride),
                  accumulator_.end(), accumulator_.begin());
        std::fill(accumulator_.end() - static_cast<std::ptrdiff_t>(hopFrames_ * stride),
                  accumulator_.end(), 0.0f);

        previousSegmentStart_ = start;
        analysisPosition_ += static_cast<double>(hopFrames_) * speed_;
    }

    discardConsumedInput();
}

void TimeStretcher::discardConsumedInput() {
    // Keep everything the next step could still reach back to: its
    // natural-continuation reference and the low end of its search.
    const long long nextNominal = std::llround(analysisPosition_);
    long long keepFrom = nextNominal - searchFrames_;
    if (previousSegmentStart_ >= 0) {
        keepFrom = std::min(keepFrom, previousSegmentStart_ + static_cast<long long>(hopFrames_));
    }
    const long long drop = keepFrom - static_cast<long long>(inputOffset_);
    if (drop <= 0) {
        return;
    }
    const size_t dropFrames = std::min(static_cast<size_t>(drop), input_.size() / channels_);
    input_.erase(input_.begin(),
                 input_.begin() + static_cast<std::ptrdiff_t>(dropFrames * channels_));
    inputOffset_ += dropFrames;
}

}  // namespace umbra
