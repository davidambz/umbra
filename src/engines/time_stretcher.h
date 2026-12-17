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

#include <cstddef>
#include <deque>
#include <vector>

namespace umbra {

// Pitch-preserving time-stretch for VideoEngine's audio track (#121), via
// WSOLA (waveform-similarity overlap-add): the output is built from
// overlapping Hann-windowed segments of the input, taken speed() times
// further apart in the input than they're laid down in the output, each
// one nudged by up to a few milliseconds to where it best lines up with
// the previous segment's natural continuation. That keeps the waveform's
// local shape — and so its pitch — intact while changing its duration,
// unlike plain resampling, which would shift pitch along with speed.
//
// Pure logic on interleaved float samples, no Win32/Media Foundation
// dependency, so it's unit-tested on its own (time_stretcher_test.cpp);
// VideoEngine's WASAPI-facing audio track just pushes decoded PCM in and
// pulls stretched PCM out.
//
// At speed 1.0 every segment's nominal position already is the natural
// continuation, so the search is skipped and the output reproduces the
// input exactly (after the first half-segment's fade-in) — normal-speed
// playback pays no quality cost for this being in the path.
class TimeStretcher {
   public:
    TimeStretcher(int sampleRate, int channels);

    // Clamped to [kMinPlaybackSpeed, kMaxPlaybackSpeed]; NaN is ignored.
    // Takes effect from the next segment on, so a change mid-stream
    // doesn't click.
    void setSpeed(double speed);
    double speed() const { return speed_; }

    // Appends frameCount frames of interleaved input.
    void push(const float* interleaved, size_t frameCount);
    // Appends frameCount frames of silence — for gaps in the decoded
    // stream and for padding a short audio track out to the clip's
    // duration so loops stay aligned with video.
    void pushSilence(size_t frameCount);

    // Copies up to maxFrames frames of stretched output into out
    // (interleaved). Returns how many frames were written — fewer than
    // asked when more input needs to be push()ed first.
    size_t pull(float* out, size_t maxFrames);

    // The input position (in input frames, counted from the very first
    // push()) that the next pull()ed output frame corresponds to — what
    // VideoEngine maps back to media time to keep video in sync with
    // what's audible. Accurate to within a fraction of one segment.
    double sourcePositionFrames() const;

    // Total input frames push()ed so far.
    size_t inputFramesPushed() const { return inputOffset_ + input_.size() / channels_; }

    int channels() const { return channels_; }
    size_t segmentFrames() const { return segmentFrames_; }

   private:
    struct OutputBlock {
        std::vector<float> samples;
        size_t consumedFrames = 0;
        double sourcePosition = 0.0;
        double speed = 1.0;
    };

    // Runs as many overlap-add steps as the buffered input allows.
    void process();
    long long bestOffset(long long nominal, long long natural) const;
    float monoAt(long long absoluteFrame) const;
    void discardConsumedInput();

    int channels_;
    size_t segmentFrames_;
    size_t hopFrames_;
    long long searchFrames_;
    std::vector<float> window_;
    double speed_ = 1.0;

    // Interleaved input, starting at absolute frame inputOffset_.
    std::vector<float> input_;
    size_t inputOffset_ = 0;
    // Nominal (unsearched) input position of the next segment.
    double analysisPosition_ = 0.0;
    // Where the previously laid-down segment actually started, or a
    // negative value before the first one.
    long long previousSegmentStart_ = -1;
    // segmentFrames_ frames of overlap-add accumulator (interleaved).
    std::vector<float> accumulator_;
    std::deque<OutputBlock> output_;
};

}  // namespace umbra
