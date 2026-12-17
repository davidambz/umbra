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

#include <d3d11.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <memory>
#include <string>

#include "engines/audio_controls.h"
#include "engines/audio_device_watcher.h"
#include "engines/playback_clock.h"
#include "engines/retry_backoff.h"
#include "engines/video_audio_track.h"
#include "engines/wallpaper_engine.h"
#include "render/fit_rect.h"

namespace umbra {

// Decodes a video file via Media Foundation and uploads each decoded frame
// into a D3D11 texture for Compositor::draw(). Loops back to the start on
// end-of-stream (per the PRD: video wallpapers play on an infinite loop).
//
// Frames are picked by timestamp against PlaybackClock's media time, not
// simply "the next frame every due tick": that's what lets playback speed
// (#121) scale media time without touching the fps cap, keeps a clip
// playing at its own frame rate whatever the cap is, and lets video follow
// the audio track. When the file has an audio stream (#119), a
// VideoAudioTrack plays it and becomes the master clock — video is
// re-anchored onto whatever is actually audible every advance(), so the
// two can't drift apart over a long session.
//
// If decoding fails kMaxConsecutiveDecodeFailures times in a row (e.g. a
// corrupt file or a mid-playback codec error), currentFrame() switches to
// nullptr rather than freezing forever on the last good frame, so a caller
// polling it can detect the engine gave up. That's not permanent, though:
// after kRetryCooldownSeconds of continued failure, advance() gives
// decoding another burst of attempts, so a transient issue (e.g. a
// momentarily locked file on a network/removable drive) doesn't blank the
// wallpaper until the app is restarted.
// Windows-only, verified manually against a live desktop session (see
// TESTING.md) — the frame-pacing/looping decision itself is delegated to
// PlaybackClock, and the audio's stretching and volume/mute handling to
// TimeStretcher/AudioControls, each unit-tested on its own.
class VideoEngine : public IWallpaperEngine, private IAudioGainSink {
   public:
    // device must outlive this VideoEngine — the decoded texture and its
    // shader resource view are created on it and recreated on it whenever
    // the source's frame size is (re)detected. Throws std::runtime_error
    // if the file can't be opened or has no video stream. A file with no
    // audio stream, or no usable audio output device, is not an error:
    // it just plays silently. enableAudio false skips audio entirely (a
    // mirrored secondary monitor, so the same soundtrack doesn't play
    // twice slightly out of step).
    VideoEngine(ID3D11Device* device, const std::string& path, int fpsCap = 60,
                bool enableAudio = true);
    ~VideoEngine() override;

    VideoEngine(const VideoEngine&) = delete;
    VideoEngine& operator=(const VideoEngine&) = delete;

    void advance(double deltaSeconds) override;
    ID3D11ShaderResourceView* currentFrame() const override { return frameView_.Get(); }
    Size frameSize() const override { return frameSize_; }
    void setPaused(bool paused) override;

    // Audio control surface (#119), effective immediately. linear is
    // clamped to [0, 1]. Harmless no-ops (beyond being remembered) for a
    // file without audio.
    void setVolume(float linear) { audioControls_.setVolume(linear); }
    void setMuted(bool muted) { audioControls_.setMuted(muted); }

    // Playback speed multiplier (#121), clamped to
    // [kMinPlaybackSpeed, kMaxPlaybackSpeed]. Audio is time-stretched
    // rather than resampled, so its pitch stays put.
    void setSpeed(double speed);

    // For a mirrored monitor (Settings::syncMonitors) playing the same
    // clip without audio of its own: re-anchors this engine onto the
    // primary's timeline so the mirrors don't drift from it.
    double timelineSeconds() const { return clock_.timelineSeconds(); }
    double durationSeconds() const { return durationSeconds_; }
    void followTimeline(double timelineSeconds);

   private:
    void openSource(const std::string& path, int fpsCap);
    // Opens reader_ with Media Foundation decoding straight into textures
    // on device_ (DXVA decode + GPU color conversion). Returns false,
    // leaving reader_ unset, if the device or driver can't do that.
    bool openGpuReader();
    void openCpuReader(const std::string& path);
    void createTexture();
    void tryOpenAudio();
    void maintainAudio(double deltaSeconds);
    int readBudgetFor(double target) const;
    void uploadSystemMemoryFrame(IMFSample* sample);
    // Shows the latest frame whose timestamp is at or before the clock's
    // current media time, seeking back to the start when the clock has
    // moved on to a new loop.
    void presentFrameForClock();
    // The original "next frame every due tick" path, for a source whose
    // duration Media Foundation can't report — there's no loop length to
    // lay a timeline out on, so neither timestamp-driven presentation nor
    // audio sync can work.
    void decodeNextFrameSequential();
    void uploadFrame(IMFSample* sample);
    bool seekToStart();
    bool seekVideoTo(double seconds);
    void recordDecodeFailure();

    // IAudioGainSink, fed by audioControls_.
    void setGain(float linearGain) override;

    static constexpr int kMaxConsecutiveDecodeFailures = 5;
    static constexpr double kRetryCooldownSeconds = 5.0;
    // Bounds on video samples read in one advance() (see readBudgetFor()):
    // the lower one leaves slack for jitter, the upper one keeps falling
    // behind from turning into one long blocking decode burst that freezes
    // every monitor's render.
    static constexpr int kMinReadsPerAdvance = 4;
    static constexpr int kMaxReadsPerAdvance = 32;
    // If video is still this far behind the clock after that many reads
    // (decoding slower than real time — e.g. the CPU fallback path on a
    // high-resolution clip), jump straight to the clock's position rather
    // than drifting further out of sync with the audio forever.
    static constexpr double kResyncThresholdSeconds = 0.5;
    static constexpr double kResyncCooldownSeconds = 2.0;

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IMFSourceReader> reader_;
    Microsoft::WRL::ComPtr<IMFDXGIDeviceManager> deviceManager_;
    // True when reader_ produces D3D11 textures (see openGpuReader()) and
    // frames are copied on the GPU; false for the system-memory fallback.
    bool gpuDecode_ = false;
    double resyncCooldownSeconds_ = 0.0;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture_;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> frameView_;

    std::wstring widePath_;
    Size frameSize_;
    double durationSeconds_ = 0.0;
    PlaybackClock clock_;
    int consecutiveDecodeFailures_ = 0;
    // >0 while waiting out kRetryCooldownSeconds after giving up; see
    // advance().
    double retryCooldownSeconds_ = 0.0;

    // Which loop of the clip the video reader is currently positioned in,
    // the next not-yet-due sample it has already read, and whether it has
    // hit end-of-stream for this loop (holding the last frame until the
    // clock wraps).
    long long videoLoop_ = 0;
    Microsoft::WRL::ComPtr<IMFSample> pendingSample_;
    double pendingSampleSeconds_ = 0.0;
    // Timestamp of the frame currently on screen, for the resync check.
    double lastPresentedSeconds_ = 0.0;
    // Clock position at the previous presentFrameForClock(), for sizing
    // the next one's read budget.
    double lastTargetSeconds_ = 0.0;
    // Set by a resync seek until the reader has decoded its way back up
    // to the clock.
    bool catchingUp_ = false;
    // From MF_MT_FRAME_RATE; 60 if the stream doesn't say.
    double frameRate_ = 60.0;
    bool videoEndOfLoop_ = false;

    bool audioWanted_ = false;
    std::unique_ptr<VideoAudioTrack> audio_;
    double audioRetryCooldownSeconds_ = 0.0;
    RetryBackoff audioRetryBackoff_{2.0, 60.0};
    AudioDeviceWatcher::Snapshot seenDevices_ = AudioDeviceWatcher::instance().snapshot();
    float gain_ = 1.0f;
    bool paused_ = false;
    AudioControls audioControls_{*this};
};

}  // namespace umbra
