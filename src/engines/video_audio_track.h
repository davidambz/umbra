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

#include <audioclient.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "engines/time_stretcher.h"

namespace umbra {

// Thrown by VideoAudioTrack's constructor when the file simply has no
// audio stream — as opposed to any other failure (no output device, a
// WASAPI error), which VideoEngine treats as possibly transient and
// retries.
class NoAudioStreamError : public std::runtime_error {
   public:
    using std::runtime_error::runtime_error;
};

// The audio half of a video wallpaper (#119): decodes the file's first
// audio stream with its own IMFSourceReader (independent of
// VideoEngine's video reader, so neither one's position constrains the
// other's), runs it through TimeStretcher for pitch-preserving playback
// speed (#121), and plays it on the default output device via WASAPI
// shared mode.
//
// Pull-driven, on the caller's thread: pump() tops the device buffer back
// up to kTargetBufferSeconds of audio each time it's called — VideoEngine
// calls it from advance(), so it needs no thread of its own, and pausing
// rendering (setPaused, while advance() simply stops being called) can't
// leave a thread feeding audio behind the user's back.
//
// Playback is laid out on the same looping media timeline VideoEngine's
// PlaybackClock uses — loop N covers [N * duration, (N+1) * duration) —
// with the audio stream padded with silence or truncated to exactly the
// clip's duration per loop, so an audio track a little shorter or longer
// than the video doesn't drift out of step a bit more on every loop.
// audibleTimelineSeconds() then reports where on that timeline the sound
// coming out of the speakers right now is, which VideoEngine slaves video
// to.
//
// Windows-only, verified manually (see TESTING.md's audio checklist) —
// the stretching and volume/mute state it leans on (TimeStretcher,
// AudioControls) are unit-tested on their own.
class VideoAudioTrack {
   public:
    // Starts playback from startTimelineSeconds (0 for a fresh engine; the
    // current video position when reopening on a new output device).
    // Throws NoAudioStreamError if path has no audio stream, or
    // std::runtime_error for any other failure to open the stream or the
    // output device.
    VideoAudioTrack(const std::wstring& path, double clipDurationSeconds,
                    double startTimelineSeconds, double speed, float gain);
    ~VideoAudioTrack();

    VideoAudioTrack(const VideoAudioTrack&) = delete;
    VideoAudioTrack& operator=(const VideoAudioTrack&) = delete;

    // Decodes and queues more audio, and starts the device stream on the
    // first call (and after setPaused(false)). Cheap when the buffer is
    // already full.
    void pump();

    void setPaused(bool paused);
    void setSpeed(double speed);
    // Applied through IAudioStreamVolume, so it's heard immediately
    // rather than after the half second of audio already queued.
    void setGain(float linearGain);

    // True once the output device or decoder failed in a way this track
    // can't recover from by itself (e.g. the device was unplugged) —
    // VideoEngine drops it and reopens a fresh one on whatever the default
    // device is by then.
    bool failed() const { return failed_; }

    // Where on the looping media timeline the currently audible sample
    // is, or nullopt before the stream has started (nothing is audible
    // yet, so there's nothing for video to follow).
    std::optional<double> audibleTimelineSeconds() const;

   private:
    void openReader(const std::wstring& path);
    // Back to the start of the stream for the next loop (see .cpp for why
    // this reopens instead of seeking).
    void rewindReader();
    void openDevice();
    bool seekReaderTo(double localSeconds);
    // Decodes one more chunk of source audio into stretcher_. Returns
    // false if nothing could be fed (decode failure).
    bool feedSource();
    // Marks the current loop's source audio as done; feedSource() then
    // pads silence to the loop boundary and seeks back to the start.
    void finishLoop();
    bool padTowardLoopEnd();
    long long absoluteFramesFed() const;
    long long loopEndFrame() const;

    static constexpr double kTargetBufferSeconds = 0.5;
    static constexpr int kMaxConsecutiveReadFailures = 5;

    Microsoft::WRL::ComPtr<IMFSourceReader> reader_;
    Microsoft::WRL::ComPtr<IAudioClient> client_;
    Microsoft::WRL::ComPtr<IAudioRenderClient> renderClient_;
    Microsoft::WRL::ComPtr<IAudioStreamVolume> streamVolume_;

    int sampleRate_ = 0;
    int channels_ = 0;
    UINT32 bufferFrames_ = 0;
    std::wstring path_;
    double clipDurationSeconds_;
    // Absolute timeline frame the first stretcher_ input frame sits at.
    long long baseFrame_ = 0;
    long long loopIndex_ = 0;
    std::optional<TimeStretcher> stretcher_;
    // A decoded sample still waiting for the silence before it (a gap in
    // the stream) to be padded out, and its timestamp.
    Microsoft::WRL::ComPtr<IMFSample> heldSample_;
    LONGLONG heldTimestamp_ = 0;
    bool paddingToLoopEnd_ = false;
    std::vector<float> scratch_;

    float gain_ = 1.0f;
    bool started_ = false;
    bool paused_ = false;
    bool failed_ = false;
    int consecutiveReadFailures_ = 0;
};

}  // namespace umbra
